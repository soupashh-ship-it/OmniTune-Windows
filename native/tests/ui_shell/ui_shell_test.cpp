// Shell input dispatch: route clicks, Ctrl+K command palette, fuzzy matches and keyboard selection.
#include "app/CoverGradient.h"
#include "app/PageTransition.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Micro.h"
#include "ui/Popups.h"
#include "ui/Shell.h"
#include "ui/MiniPlacement.h"
#include "ui/TextBox.h"
#include "ui/TitleBar.h"
#include "ui/SidebarLayout.h"
#include "ui/PageHost.h"
#include "ui/QueuePanelLayout.h"
#include "ui/NowPlayingLayout.h"
#include "ui/ShellInternal.h"
#include "ui/Window.h"
#include "ui/Controls.h"
#include "ui/Layout.h"
#include "ui/ArtistTrackInfoPage.h"
#include "ui/ConnectScreen.h"
#include "ui/CollapsingHeader.h"
#include "ui/ShelfTrack.h"
#include "ui/TrackTable.h"
#include "ui/HomeSearchPage.h"
#include "ui/PodcastsSocialProfilePage.h"
#include "TestHarness.h"

#include <algorithm>
#include <vector>

#include <cmath>
#include <string_view>
#include <unordered_set>

namespace {

// Existing route fixtures use coordinates relative to the former 48-DIP page origin.
// Translate only page points; shell chrome and player coordinates remain window DIPs.
ot::ui::Point pageFixturePoint(ot::ui::ShellState& state, float x, float y) {
    const ot::ui::SidebarLayout sidebar(static_cast<float>(state.windowWidth), state.sidebarWidth, state.sidebarCollapsed);
    const auto margins = ot::ui::PageMargins::forWidth(static_cast<float>(state.windowWidth));
    const float bottom = static_cast<float>(state.windowHeight) - 88.0f -
        (sidebar.compact ? ot::ui::SidebarLayout::compactNavHeight : 0.0f);
    auto* window = ot::ui::shellUiWindow(state);
    if ((!window || !window->hasModal()) && state.route != ot::ui::Route::Home && state.route != ot::ui::Route::Search && state.route != ot::ui::Route::YearReview && state.route != ot::ui::Route::NowPlaying &&
        !(state.queueDrawerOpen && x >= state.windowWidth - 380.0f) &&
        x >= sidebar.width + margins.x && y >= 48.0f && y < bottom)
        y += margins.top - 8.0f;
    return {x, y};
}

void collectRetainedFocusStops(ot::ui::Widget* node, bool eligible, std::vector<ot::ui::Widget*>& stops) {
    eligible = eligible && node->visible() && node->enabled();
    const bool empty = node->rect().width() <= 0.0f || node->rect().height() <= 0.0f;
    if (eligible && node->focusable && !empty) stops.push_back(node);
    if (empty && node->clipsChildren) eligible = false;
    for (const auto& child : node->children()) collectRetainedFocusStops(child.get(), eligible, stops);
}

int retainedFocusIndex(ot::ui::ShellState& state) {
    ot::ui::Window* window = ot::ui::shellUiWindow(state);
    if (!window || !window->root()) return -1;
    std::vector<ot::ui::Widget*> stops;
    collectRetainedFocusStops(window->root(), true, stops);
    const auto it = std::find(stops.begin(), stops.end(), window->focusedWidget());
    return it == stops.end() ? -1 : static_cast<int>(it - stops.begin());
}

bool retainedKeyboardFocus(ot::ui::ShellState& state) {
    auto* window = ot::ui::shellUiWindow(state);
    return window && window->focusVisible() && window->focusedWidget();
}

bool retainedTextInputFocused(ot::ui::ShellState& state) {
    auto* window = ot::ui::shellUiWindow(state);
    return window && dynamic_cast<ot::ui::TextBox*>(window->focusedWidget()) != nullptr;
}

bool focusRetainedAt(ot::ui::ShellState& state, float x, float y) {
    const auto point = pageFixturePoint(state, x, y);
    x = point.x;
    y = point.y;
    auto* window = ot::ui::shellUiWindow(state);
    if (!window) return false;
    std::vector<ot::ui::Widget*> stops;
    collectRetainedFocusStops(window->root(), true, stops);
    ot::ui::Widget* target = nullptr;
    for (ot::ui::Widget* stop : stops) {
        if (stop->toWindow(stop->focusRect()).contains(x, y)) {
            target = stop;
            break;
        }
    }
    if (!target) {
        return false;
    }
    window->focusByKeyboard(target);
    ot::ui::syncShellWindow(*window, state);
    return window->focusedWidget() == target && window->focusVisible();
}

bool focusFirstRetainedTextBox(ot::ui::ShellState& state) {
    auto* window = ot::ui::shellUiWindow(state);
    if (!window || !window->root()) return false;
    std::vector<ot::ui::Widget*> stops;
    collectRetainedFocusStops(window->root(), true, stops);
    const auto found = std::find_if(stops.begin(), stops.end(), [](ot::ui::Widget* widget) {
        return dynamic_cast<ot::ui::TextBox*>(widget) != nullptr;
    });
    if (found == stops.end()) return false;
    window->focusByKeyboard(*found);
    ot::ui::syncShellWindow(*window, state);
    return window->focusedWidget() == *found && window->focusVisible();
}

bool handleShellTestInput(ot::ui::ShellState& state, const ot::ui::ShellInput& input) {
    static std::unordered_set<const ot::ui::ShellState*> pressedStates;
    auto translated = input;
    if (input.kind == ot::ui::ShellInputKind::PointerDown || input.kind == ot::ui::ShellInputKind::PointerUp ||
        input.kind == ot::ui::ShellInputKind::PointerMove || input.kind == ot::ui::ShellInputKind::Wheel) {
        const auto p = pageFixturePoint(state, input.x, input.y);
        translated.x = p.x;
        translated.y = p.y;
    }
    if (input.kind == ot::ui::ShellInputKind::PointerDown) {
        pressedStates.insert(&state);
        return ot::ui::handleInput(state, translated);
    }
    if (input.kind != ot::ui::ShellInputKind::PointerUp || pressedStates.erase(&state) > 0)
        return ot::ui::handleInput(state, translated);
    ot::ui::ShellInput down = translated;
    down.kind = ot::ui::ShellInputKind::PointerDown;
    const bool downHandled = ot::ui::handleInput(state, down);
    const bool upHandled = ot::ui::handleInput(state, translated);
    return downHandled || upHandled;
}

ot::ui::NowPlayingLayout nowLayout(const ot::ui::ShellState& state) {
    return {static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight)};
}

ot::ui::ShellInput atRect(ot::ui::ShellInputKind kind, const ot::gfx::Rect& rect) {
    return {kind, (rect.left + rect.right) * .5f, (rect.top + rect.bottom) * .5f};
}

bool clickNow(ot::ui::ShellState& state, const ot::gfx::Rect& rect) {
    return handleShellTestInput(state, atRect(ot::ui::ShellInputKind::PointerUp, rect));
}

// Retained routes use local layout. Locate their live controls instead of legacy page coordinates.
template<class T, class Pred>
T* findPageControl(ot::ui::ShellState& state, Pred pred, size_t index = 0) {
    auto* wnd = ot::ui::shellUiWindow(state);
    if (!wnd) return nullptr;
    T* found = nullptr;
    std::function<void(ot::ui::Widget*)> visit = [&](ot::ui::Widget* w) {
        if (!w || found || !w->visible()) return;
        if (auto* t = dynamic_cast<T*>(w); t && pred(*t)) {
            if (index == 0) { found = t; return; }
            --index;
        }
        for (const auto& child : w->children()) visit(child.get());
    };
    visit(wnd->root());
    return found;
}

bool retainedPointer(ot::ui::ShellState& state, ot::ui::Point point, ot::ui::ShellInputKind kind,
                     bool control = false, bool shift = false) {
    ot::ui::ShellInput input{kind, point.x, point.y};
    input.controlPressed = control;
    input.shiftPressed = shift;
    return ot::ui::handleInput(state, input);
}

bool clickRetainedRect(ot::ui::ShellState& state, ot::ui::Widget* widget, ot::ui::Rect local,
                       bool control = false, bool shift = false) {
    if (!widget) return false;
    for (auto* p = widget->parent(); p; p = p->parent()) {
        auto* scroll = dynamic_cast<ot::ui::ScrollView*>(p);
        if (!scroll) continue;
        auto r = widget->toWindow(local);
        const auto view = scroll->toWindow(scroll->rect());
        if (r.top < view.top || r.bottom > view.bottom)
            scroll->scrollTo(scroll->scrollY() + r.cy() - view.cy(), false);
    }
    const auto r = widget->toWindow(local);
    const ot::ui::Point point{r.cx(), r.cy()};
    const bool a = retainedPointer(state, point, ot::ui::ShellInputKind::PointerDown, control, shift);
    const bool b = retainedPointer(state, point, ot::ui::ShellInputKind::PointerUp, control, shift);
    return a || b;
}

void snapRetainedWidgetIntoView(ot::ui::Widget* widget) {
    if (!widget) return;
    widget->scrollIntoView();
    for (auto* parent = widget->parent(); parent; parent = parent->parent()) {
        if (auto* scroll = dynamic_cast<ot::ui::ScrollView*>(parent))
            scroll->scrollTo(scroll->scrollTarget(), false);
    }
    if (auto* window = widget->window()) window->runLayout();
}

bool clickPageButton(ot::ui::ShellState& s, const std::wstring& label) {
    auto* window = ot::ui::shellUiWindow(s);
    if (!window) return false;
    window->runLayout();
    auto* b = findPageControl<ot::ui::Button>(s, [&](const auto& w) { return w.label() == label; });
    return b && clickRetainedRect(s, b, b->rect());
}

bool activateNamedButton(ot::ui::ShellState& state, const std::wstring& label, size_t index = 0) {
    auto* window = ot::ui::shellUiWindow(state);
    if (!window) return false;
    window->runLayout();
    auto* button = findPageControl<ot::ui::Button>(state, [&](const auto& b) { return b.label() == label && b.enabled(); }, index);
    if (!button) return false;
    window->focusByKeyboard(button);
    return window->keyDown(VK_RETURN);
}

bool activateMenuChoice(ot::ui::ShellState& state, const std::wstring& label, int index) {
    if (!activateNamedButton(state, label)) return false;
    auto* window = ot::ui::shellUiWindow(state);
    auto* menu = window ? window->findOverlay<ot::ui::Menu>() : nullptr;
    if (!menu) return false;
    window->runLayout();
    const auto rect = menu->itemRect(0, index);
    const ot::ui::Point point{rect.cx(), rect.cy()};
    const bool down = retainedPointer(state, point, ot::ui::ShellInputKind::PointerDown);
    const bool up = retainedPointer(state, point, ot::ui::ShellInputKind::PointerUp);
    return down || up;
}

bool clickSearchAdvancedOption(ot::ui::ShellState& state, size_t index) {
    auto* window = ot::ui::shellUiWindow(state);
    if (!window || !clickPageButton(state, L"More")) return false;
    auto* menu = window->findOverlay<ot::ui::Menu>();
    if (!menu) return false;
    window->runLayout();
    const auto rect = menu->itemRect(0, static_cast<int>(index));
    const auto point = ot::ui::Point{rect.cx(), rect.cy()};
    const bool down = retainedPointer(state, point, ot::ui::ShellInputKind::PointerDown);
    const bool up = retainedPointer(state, point, ot::ui::ShellInputKind::PointerUp);
    return down || up;
}

template<class T>
T* findControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip) {
    return findPageControl<T>(state, [&](const auto& widget) { return widget.tooltip() == tooltip; });
}
bool clickControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip) {
    auto* widget = findControlByTooltip<ot::ui::Widget>(state, tooltip);
    return widget && clickRetainedRect(state, widget, widget->rect());
}
bool activateControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip) {
    auto* widget = findControlByTooltip<ot::ui::Widget>(state, tooltip);
    auto* window = ot::ui::shellUiWindow(state);
    if (!widget || !window || !widget->focusable || !widget->visible()) return false;
    window->focusByKeyboard(widget);
    return ot::ui::handleInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter});
}
bool focusControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip) {
    auto* widget = findControlByTooltip<ot::ui::Widget>(state, tooltip);
    auto* window = ot::ui::shellUiWindow(state);
    if (!widget || !window || !widget->focusable || !widget->visible()) return false;
    window->focusByKeyboard(widget);
    ot::ui::syncShellWindow(*window, state);
    return window->focusedWidget() == widget;
}
bool typeIntoControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip, std::wstring_view text) {
    auto* field = findControlByTooltip<ot::ui::TextBox>(state, tooltip);
    if (!field || !clickRetainedRect(state, field, field->rect())) return false;
    for (wchar_t ch : text)
        if (!ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}))
            return false;
    return true;
}
bool replaceTextControlByTooltip(ot::ui::ShellState& state, std::wstring_view tooltip, std::wstring_view text) {
    auto* field = findControlByTooltip<ot::ui::TextBox>(state, tooltip);
    if (!field || !clickRetainedRect(state, field, field->rect())) return false;
    field->selectAll();
    for (wchar_t ch : text)
        if (!ot::ui::handleInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}))
            return false;
    return true;
}
bool activatePageButtonByKeyboard(ot::ui::ShellState& s, const std::wstring& label) {
    auto* window = ot::ui::shellUiWindow(s);
    if (!window) return false;
    window->runLayout();
    auto* button = findPageControl<ot::ui::Button>(s, [&](const auto& w) { return w.label() == label; });
    if (!button || !button->focusable || button->rect().width() <= 0.0f || button->rect().height() <= 0.0f)
        return false;
    window->focusByKeyboard(button);
    return ot::ui::handleInput(s,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter});
}
bool clickLibraryCell(ot::ui::ShellState& s, size_t index, bool play = false) {
    auto* view = findPageControl<ot::ui::LibraryView>(s, [](const auto&) { return true; });
    if (!view || index >= view->count()) return false;
    return clickRetainedRect(s, view, play ? view->playRect(index) : view->cellRect(index));
}
bool clickTrackTableRow(ot::ui::ShellState& s, size_t index, bool control = false, bool shift = false) {
    auto* table = findPageControl<ot::ui::TrackTable>(s, [](const auto&) { return true; });
    if (!table || index >= table->model().size()) return false;
    const auto row = table->rowRect(index);
    const auto columns = table->columnLayout();
    const float x = columns.title + (std::min)(20.0f, columns.titleW * 0.5f);
    return clickRetainedRect(s, table, {x - 2, row.top + 1, x + 2, row.bottom - 1}, control, shift);
}
bool clickTrackTableHeader(ot::ui::ShellState& s, float xOffset) {
    auto* table = findPageControl<ot::ui::TrackTable>(s, [](const auto&) { return true; });
    if (!table) return false;
    const auto bounds = table->toWindow(table->rect());
    const auto columns = table->columnLayout();
    const float x = bounds.left + (columns.title - table->rect().left) + xOffset;
    const ot::ui::Point point{x, bounds.top + 10.0f};
    const bool down = retainedPointer(s, point, ot::ui::ShellInputKind::PointerDown);
    const bool up = retainedPointer(s, point, ot::ui::ShellInputKind::PointerUp);
    return down || up;
}
bool clickHero(ot::ui::ShellState& s) {
    auto* b = findPageControl<ot::ui::PlayButton>(s, [](const auto&) { return true; });
    return b && clickRetainedRect(s, b, b->rect());
}
bool clickShelf(ot::ui::ShellState& s, size_t shelfIndex, size_t cardIndex = 0, bool play = false) {
    auto* shelf = findPageControl<ot::ui::ShelfTrack>(s, [](const auto&) { return true; }, shelfIndex);
    if (!shelf) return false;
    const auto r = shelf->cardRect(cardIndex);
    if (r.right > shelf->rect().right || r.left < shelf->rect().left)
        shelf->restorePosition(static_cast<float>(cardIndex) * (shelf->cardWidth() + ot::ui::LibraryGeometry::gap), 0);
    const auto card = shelf->cardRect(cardIndex);
    if (play) return clickRetainedRect(s, shelf, {card.right - 60, card.top + card.width() - 60,
                                                  card.right - 12, card.top + card.width() - 12});
    // The center of the artwork opens the card.
    return clickRetainedRect(s, shelf, {card.left, card.top, card.right, card.top + card.width()});
}
bool activateSearchTrack(ot::ui::ShellState& s, size_t index = 0, bool queue = false) {
    auto* table = findPageControl<ot::ui::TrackTable>(s, [](const auto&) { return true; });
    auto* wnd = ot::ui::shellUiWindow(s);
    if (!table || !wnd || index >= table->model().size()) return false;
    table->selectRows({index});
    wnd->focusByKeyboard(table);
    return ot::ui::handleInput(s, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter, queue});
}

void testHomeSearchRetainedGeometryAndStates() {
    using namespace ot::ui;
    frame::begin(12000);
    using G = detail::HomeSearchGeometry;
    EXPECT(G::quickColumns(599) == 2);
    EXPECT(G::quickColumns(600) == 3);
    EXPECT(G::quickColumns(879) == 3);
    EXPECT(G::quickColumns(880) == 4);
    EXPECT_EQ(G::heroHeight(479), 148.f);
    EXPECT_EQ(G::heroHeight(480), 176.f);
    EXPECT_EQ(G::heroHeight(720), 216.f);
    EXPECT_EQ(G::greetingSize(559), 36.f);
    EXPECT_EQ(G::greetingSize(560), 44.f);
    EXPECT_EQ(G::greetingSize(900), 56.f);
    EXPECT(!G::wideSearchResults(856));
    EXPECT(G::wideSearchResults(1104));
    ot::gfx::Text monoLabel(L"REFRESHED DAILY", ot::gfx::type::monoLabel);
    auto plainStyle = ot::gfx::type::monoLabel;
    plainStyle.tracking = 0;
    ot::gfx::Text plainLabel(L"REFRESHED DAILY", plainStyle);
    EXPECT(monoLabel.measure().w > plainLabel.measure().w);
    Label refreshedLabel(L"REFRESHED DAILY", ot::gfx::type::monoLabel, Tone::Tertiary);
    EXPECT(refreshedLabel.naturalWidth() >= monoLabel.measure().w - 1.f);
    const auto wide = detail::searchFilterRects(944);
    const auto narrow = detail::searchFilterRects(468);
    EXPECT(wide.size() == 9 && wide.back().top == 0);
    EXPECT(narrow.size() == 9 && narrow.back().top > 0);
    for (const auto& r : narrow) EXPECT(r.right <= 468 && r.height() == 32);
    EXPECT(detail::searchHeaderHeight(468) > detail::searchHeaderHeight(944));

    ShellState home;
    home.homeShelves.push_back({L"Recommendations", {}});
    for (int i = 0; i < 20; ++i)
        home.homeShelves[0].items.push_back({std::to_string(i), "album-id", "album", L"Album", L"Artist"});
    auto model = detail::makeHomeSearchModel(home);
    EXPECT(!model.greeting.empty() && !model.telemetryDate.empty());
    EXPECT_EQ(model.prompt, std::wstring(L"what should we play?"));
    EXPECT(model.librarySummary.find(L"PLAYLISTS") != std::wstring::npos);
    const auto hero = std::find_if(model.sections.begin(), model.sections.end(),
        [](const auto& sec) { return sec.kind == detail::HomeSearchSection::Kind::Hero; });
    EXPECT(hero != model.sections.end() && hero->eyebrow == L"CONTINUE WHERE YOU LEFT OFF");
    const auto quickAccess = std::find_if(model.sections.begin(), model.sections.end(),
        [](const auto& sec) { return sec.kind == detail::HomeSearchSection::Kind::Tiles && sec.title.empty(); });
    EXPECT(quickAccess != model.sections.end() && quickAccess->items.size() == 8);
    if (quickAccess != model.sections.end()) {
        std::vector<std::wstring> labels;
        for (const auto& quickItem : quickAccess->items) labels.push_back(quickItem.cell.title);
        EXPECT(std::find(labels.begin(), labels.end(), L"Downloads") != labels.end());
        EXPECT(std::find(labels.begin(), labels.end(), L"Stats") != labels.end());
        EXPECT(std::find(labels.begin(), labels.end(), L"Search") != labels.end());
    }
    const auto shelf = std::find_if(model.sections.begin(), model.sections.end(),
        [](const auto& sec) { return sec.title == L"Recommendations"; });
    EXPECT(shelf != model.sections.end() && shelf->items.size() == 20);
    if (shelf != model.sections.end()) {
        shelf->items.back().open();
        EXPECT_EQ(home.requestOpenShelfCardBrowseId, std::string("album-id"));
    }

    ShellState search;
    search.route = Route::Search;
    search.windowWidth = 500;
    search.searchMoodsLoading = true;
    auto loading = detail::makeHomeSearchModel(search);
    EXPECT(loading.filters.size() == 9);
    if (loading.filters.size() == 9) {
        const std::vector<std::wstring> labels{L"All", L"Songs", L"Artists", L"Albums", L"Playlists",
                                               L"Videos", L"Podcasts", L"Audiobooks", L"Local"};
        for (size_t i = 0; i < labels.size(); ++i) EXPECT_EQ(loading.filters[i].cell.title, labels[i]);
    }
    EXPECT(!loading.sections.empty() && loading.sections.back().subtitle == L"Loading moods\u2026");
    search.searchMoodsLoading = false;
    search.searchMoodsError = L"Offline";
    auto error = detail::makeHomeSearchModel(search);
    EXPECT(!error.sections.empty() && static_cast<bool>(error.sections.back().action));
    error.sections.back().action();
    EXPECT(search.requestLoadSearchMoods);

    auto* wnd = shellUiWindow(search);
    EXPECT(wnd != nullptr);
    if (!wnd) return;
    EXPECT(clickPageButton(search, L"Albums"));
    EXPECT(search.searchFilter == SearchFilterMode::YouTubeAlbums);
    EXPECT(wnd->focusVisible() == false || wnd->focusedWidget() != nullptr);
    EXPECT(clickPageButton(search, L"Videos"));
    EXPECT(search.searchFilter == SearchFilterMode::YouTubeVideos);
    EXPECT(clickPageButton(search, L"Podcasts"));
    EXPECT(search.searchFilter == SearchFilterMode::Podcasts);
    EXPECT(clickPageButton(search, L"Local"));
    EXPECT(search.searchFilter == SearchFilterMode::Local);
    detail::setSearchFilter(search, SearchFilterMode::Lyrics);
    EXPECT(search.searchFilter == SearchFilterMode::Lyrics);

    ShellState localResult;
    localResult.route = Route::Search;
    localResult.searchFilter = SearchFilterMode::Local;
    localResult.query = L"Chromatic";
    SearchResultRowState localRow;
    localRow.title = L"Chromatic Current";
    localRow.artist = L"Fixture Artist";
    localRow.localPath = L"C:\\fixture\\chromatic-current.flac";
    localRow.durationMs = 60'000;
    localResult.searchResults.push_back(localRow);
    const auto localModel = detail::makeHomeSearchModel(localResult);
    const auto localSection = std::find_if(localModel.sections.begin(), localModel.sections.end(),
        [](const auto& sec) { return sec.title == L"Songs"; });
    EXPECT(localSection != localModel.sections.end() && !localSection->items.empty());
    if (localSection != localModel.sections.end() && !localSection->items.empty()) localSection->items.front().open();
    EXPECT_EQ(localResult.requestPlaybackPath, std::wstring(L"C:\\fixture\\chromatic-current.flac"));

    ShellState podcastResult;
    podcastResult.route = Route::Search;
    podcastResult.searchFilter = SearchFilterMode::Podcasts;
    podcastResult.query = L"design";
    SearchResultRowState podcastRow;
    podcastRow.kind = "podcast";
    podcastRow.browseId = "https://example.test/feed.xml";
    podcastRow.title = L"Design Talks";
    podcastResult.searchResults.push_back(podcastRow);
    const auto podcastModel = detail::makeHomeSearchModel(podcastResult);
    const auto podcastSection = std::find_if(podcastModel.sections.begin(), podcastModel.sections.end(),
        [](const auto& sec) { return sec.title == L"Podcasts"; });
    EXPECT(podcastSection != podcastModel.sections.end() && !podcastSection->items.empty());
    if (podcastSection != podcastModel.sections.end() && !podcastSection->items.empty())
        podcastSection->items.front().open();
    EXPECT_EQ(podcastResult.route, Route::Podcasts);
    EXPECT_EQ(podcastResult.requestPodcastOpenFeedUrl, std::string("https://example.test/feed.xml"));

    ShellState suggestions;
    suggestions.route = Route::Search;
    suggestions.searchFocused = true;
    suggestions.query = L"D";
    suggestions.recentSearches.push_back({"query", "recent-daft-punk", L"Daft Punk", L"Recent search", 1});
    detail::applyTextFieldChange(suggestions, detail::FieldId::SearchQuery);
    EXPECT(suggestions.searchSuggestionsOpen);
    EXPECT(detail::submitTextField(suggestions, detail::FieldId::SearchQuery, false));
    EXPECT_EQ(suggestions.query, std::wstring(L"Daft Punk"));
    EXPECT(!suggestions.searchSuggestionsOpen && suggestions.requestSearchRefresh);
    frame::begin(13000);
}

void testSidebarNavigation() {
    ot::ui::ShellState state;
    const bool handled = handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 126.0f, 0, ot::ui::ShellKey::Other});
    EXPECT(handled);
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
    state.searchFocused = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 340.0f, 92.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFocused);

    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);
    EXPECT(!state.searchFocused);
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("liked-songs", &recognized) == ot::ui::Route::LikedSongs);
    EXPECT(recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::LikedSongs), std::string_view("liked-songs"));
}

void testLibraryLikedSongsNavigation() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    EXPECT(clickLibraryCell(state, 0));
    EXPECT(state.route == ot::ui::Route::LikedSongs);
    EXPECT(activateMenuChoice(state, L"Filters", 4));
    EXPECT(state.route == ot::ui::Route::Library);
}

void testLocalPlaylistsCollectionAndEditor() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("playlists", &recognized) == ot::ui::Route::Playlists);
    EXPECT(recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Playlists), std::string_view("playlists"));

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    EXPECT(clickPageButton(state, L"Import"));
    EXPECT(state.route == ot::ui::Route::Playlists);
    EXPECT(clickPageButton(state, L"Create Playlist"));
    EXPECT(state.requestCreatePlaylist);
    EXPECT_EQ(state.playlistNameInput, std::wstring(L"Playlist 1"));
    state.requestCreatePlaylist = false;

    state.localPlaylists.push_back({"local:mix", L"Road Mix", L"", {
        {"local:one", L"C:\\Music\\one.mp3", L"First Song", L"Singer", L"Album", 180'000},
        {"local:two", L"C:\\Music\\two.mp3", L"Second Song", L"Singer", L"Album", 200'000}}});
    state.selectedPlaylistId = "local:mix";
    state.playlistNameInput = L"Road Mix";
    auto* name = findPageControl<ot::ui::TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"collection.playlist-name";
    });
    EXPECT(name && clickRetainedRect(state, name, name->rect()));
    if (auto* window = ot::ui::shellUiWindow(state)) {
        ot::ui::syncShellWindow(*window, state);
        EXPECT(name && window->focusedWidget() == name);
    }
    EXPECT(state.playlistNameFocused);
    for (wchar_t ch : std::wstring_view(L" Session"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(retainedKeyboardFocus(state));
    EXPECT(!state.playlistNameFocused);
    EXPECT(clickPageButton(state, L"Save"));
    EXPECT(state.requestSavePlaylistDetails);
    state.requestSavePlaylistDetails = false;
    auto* description = findPageControl<ot::ui::TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"collection.playlist-description";
    });
    EXPECT(description && clickRetainedRect(state, description, description->rect()));
    if (auto* window = ot::ui::shellUiWindow(state)) {
        ot::ui::syncShellWindow(*window, state);
        EXPECT(description && window->focusedWidget() == description);
    }
    EXPECT(state.playlistDescriptionFocused);
    for (wchar_t ch : std::wstring_view(L"Driving songs"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(clickPageButton(state, L"Save"));
    EXPECT(state.requestSavePlaylistDetails);
    EXPECT_EQ(state.playlistNameInput, std::wstring(L"Road Mix Session"));
    EXPECT_EQ(state.playlistDescriptionInput, std::wstring(L"Driving songs"));
    state.requestSavePlaylistDetails = false;

    state.playbackActive = true;
    EXPECT(clickPageButton(state, L"Add Current Track"));
    EXPECT(state.requestAddCurrentTrackToPlaylist);
    state.requestAddCurrentTrackToPlaylist = false;

    EXPECT(clickTrackTableRow(state, 0));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\one.mp3"));
    state.requestPlaybackPath.clear();
    EXPECT(clickPageButton(state, L"Move Down"));
    EXPECT(state.requestMovePlaylistTrackDown);
    state.requestMovePlaylistTrackDown = false;
    EXPECT(clickTrackTableRow(state, 1));
    EXPECT_EQ(state.selectedPlaylistTrack, static_cast<std::size_t>(1));
    auto* moveDown = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Move Down";
    });
    EXPECT(moveDown && !moveDown->enabled());
    EXPECT(clickTrackTableRow(state, 0));
    auto* table = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(table && window);
    if (table && window && table->model().size() > 1) {
        const auto source = table->toWindow(table->rowRect(0));
        const auto target = table->toWindow(table->rowRect(1));
        const auto columns = table->columnLayout();
        const ot::ui::Point from{source.left + (columns.title - table->rect().left) + 20, source.cy()};
        const ot::ui::Point to{target.left + (columns.title - table->rect().left) + 20, target.cy()};
        EXPECT(retainedPointer(state, from, ot::ui::ShellInputKind::PointerDown));
        EXPECT(retainedPointer(state, to, ot::ui::ShellInputKind::PointerMove));
        EXPECT(window->hasPointerCapture());
        EXPECT(retainedPointer(state, to, ot::ui::ShellInputKind::PointerUp));
    }
    EXPECT(state.requestReorderPlaylistTrack);
    EXPECT_EQ(state.playlistReorderSource, static_cast<std::size_t>(0));
    EXPECT_EQ(state.playlistReorderTarget, static_cast<std::size_t>(1));
    state.requestReorderPlaylistTrack = false;
    EXPECT(clickPageButton(state, L"Remove Track"));
    EXPECT(state.requestRemovePlaylistTrack);
    state.requestRemovePlaylistTrack = false;
    state.playlistUndoAvailable = true;
    EXPECT(clickPageButton(state, L"Undo"));
    EXPECT(state.requestUndoPlaylistEdit);
    state.requestUndoPlaylistEdit = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Undo, false, 0, true}));
    EXPECT(state.requestUndoPlaylistEdit);
    state.requestUndoPlaylistEdit = false;
    EXPECT(clickPageButton(state, L"Choose Cover"));
    EXPECT(state.requestChoosePlaylistCover);
    state.requestChoosePlaylistCover = false;
    auto* removeCover = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Remove Cover";
    });
    EXPECT(removeCover && !removeCover->enabled());
    EXPECT(!state.requestRemovePlaylistCover);
    state.localPlaylists[0].coverPath = L"C:\\OmniTune\\playlist-covers\\mix.jpg";
    EXPECT(clickPageButton(state, L"Remove Cover"));
    EXPECT(state.requestRemovePlaylistCover);
    state.requestRemovePlaylistCover = false;

    state.playlistStoreReady = false;
    state.requestCreatePlaylist = false;
    state.selectedPlaylistId.clear();
    auto* create = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Create Playlist";
    });
    EXPECT(create && !create->enabled());
    EXPECT(!state.requestCreatePlaylist);
}

void testPlaylistListScrollSurface() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Playlists;
    for (int index = 0; index < 24; ++index)
        state.localPlaylists.push_back({"local:" + std::to_string(index), L"Playlist", L"", {}});
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Wheel, 500.0f, 260.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Playlists)].targetOffset > 0.0f);
    for (int frame = 0; frame < 120; ++frame) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Playlists)].offset > 0.0f);
}

void testHomeLikedSongsTileOpensCollection() {
    ot::ui::ShellState state;
    EXPECT(clickPageButton(state, L"Liked Songs"));
    EXPECT(state.route == ot::ui::Route::LikedSongs);
}

void testSearchKeyboardFlow() {
    // Legacy inline CommandPalette was retired in Stage 5 (moved to retained app/CommandPalette).
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(!handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Search}));
    EXPECT(state.route == ot::ui::Route::Settings);
}

void testLikedSongsRowsPlayAndScroll() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LikedSongs;
    for (int i = 0; i < 24; ++i) {
        const std::wstring title = L"Liked track " + std::to_wstring(i);
        state.likedTracks.push_back({"local:" + std::to_string(i), title, L"Artist", L"Album",
                                     L"C:\\Music\\Track " + std::to_wstring(i) + L".mp3", 180'000});
    }
    EXPECT(clickTrackTableRow(state, 0));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Track 0.mp3"));
    EXPECT_EQ(state.requestPlaybackTitle, std::wstring(L"Liked track 0"));

    state.requestPlaybackPath.clear();
    auto* table = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(table && window);
    if (table && window) window->focusByKeyboard(table);
    EXPECT(window && window->focusedWidget() == table);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Track 0.mp3"));

    state.requestPlaybackPath.clear();
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Wheel, 500.0f, 205.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LikedSongs)].targetOffset > 0.0f);
    for (int frame = 0; frame < 120; ++frame) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LikedSongs)].offset > 0.0f);
}

void testShellKeyboardFocusAcrossRoutesAndText() {
    ot::ui::ShellState state;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(retainedKeyboardFocus(state));
    EXPECT_EQ(retainedFocusIndex(state), 0);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(retainedFocusIndex(state), 1);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.searchFocused);
    EXPECT(retainedTextInputFocused(state));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'Q', ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"Q");

    ot::ui::Widget* queryBox = ot::ui::shellUiWindow(state)->focusedWidget();
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT(!state.searchFocused);
    EXPECT(ot::ui::shellUiWindow(state)->focusedWidget() != queryBox);
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab, true}));
    EXPECT(retainedTextInputFocused(state));
    EXPECT(state.searchFocused);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'Z', ot::ui::ShellKey::Other}));
    EXPECT(state.query == L"QZ");
}

void testSearchResultArrowFocusAndVolumeKeyboardControl() {
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"test";
    search.searchResults = {{"one", L"One", L"Artist", L"1:00", 60'000},
                            {"two", L"Two", L"Artist", L"2:00", 120'000}};
    EXPECT(focusFirstRetainedTextBox(search));
    EXPECT(retainedTextInputFocused(search));
    EXPECT(handleShellTestInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT(retainedKeyboardFocus(search));
    auto* table = dynamic_cast<ot::ui::TrackTable*>(ot::ui::shellUiWindow(search)->focusedWidget());
    EXPECT(table != nullptr);
    if (table) {
        EXPECT(handleShellTestInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
        EXPECT(table->model().cursor() == 1);
        EXPECT(handleShellTestInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
        EXPECT(table->model().cursor() == 0);
        EXPECT(handleShellTestInput(search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
        EXPECT(retainedTextInputFocused(search));
    }

    ot::ui::ShellState settings;
    settings.route = ot::ui::Route::Settings;
    EXPECT(focusControlByTooltip(settings, L"settings.playback.volume"));
    EXPECT(handleShellTestInput(settings, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(settings.volumePercent, 65);
    EXPECT(settings.requestAudioSettingsChange);
}

void testSearchFilterFocusSurvivesTopologyRebuild() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.query = L"keep this query";
    auto* window = ot::ui::shellUiWindow(state);
    auto* localPill = findPageControl<ot::ui::Button>(state,
        [](const auto& button) { return button.label() == L"Local"; });
    EXPECT(localPill != nullptr);
    if (window && localPill) {
        window->focusByKeyboard(localPill);
        ot::ui::syncShellWindow(*window, state);
    }
    EXPECT(window && !dynamic_cast<ot::ui::TextBox*>(window->focusedWidget()));

    EXPECT(clickSearchAdvancedOption(state, 2));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::Lyrics);
    EXPECT(!state.searchFocused);
    EXPECT(window && !dynamic_cast<ot::ui::TextBox*>(window->focusedWidget()));
    const std::wstring queryAfterFilterClick = state.query;
    if (window) window->charInput(L'X');
    EXPECT_EQ(state.query, queryAfterFilterClick);
}

void testShellRetainedHostLifetime() {
    ot::ui::ShellState attached;
    ot::ui::Window host;
    ot::ui::mountShellWindow(host, attached);
    host.setRoot(std::make_unique<ot::ui::Widget>());
    EXPECT(ot::ui::shellUiWindow(attached) == &host);
    EXPECT(host.root() != nullptr);

    ot::ui::ShellState detached;
    std::weak_ptr<void> hostLifetime;
    {
        ot::ui::Window shortLivedHost;
        ot::ui::mountShellWindow(shortLivedHost, detached);
        hostLifetime = shortLivedHost.lifetimeToken();
    }
    EXPECT(hostLifetime.expired());
    auto* replacement = ot::ui::shellUiWindow(detached);
    EXPECT(replacement && replacement->root());
    EXPECT(replacement && !replacement->lifetimeToken().expired());
}

void testDragCaptureCancellationKeepsLastValue() {
    ot::ui::ShellState seek;
    seek.windowWidth = 1280;
    seek.windowHeight = 800;
    seek.route = ot::ui::Route::NowPlaying;
    seek.playbackActive = true;
    seek.playbackDurationMs = 180'000;
    auto* seekWindow = ot::ui::shellUiWindow(seek);
    EXPECT(seekWindow && seekWindow->mouseDown({(nowLayout(seek).seek.left + nowLayout(seek).seek.right) * .5f, (nowLayout(seek).seek.top + nowLayout(seek).seek.bottom) * .5f}));
    if (seekWindow) seekWindow->mouseMove({nowLayout(seek).seek.right - 10, (nowLayout(seek).seek.top + nowLayout(seek).seek.bottom) * .5f});
    const int64_t lastSeek = seek.requestSeekMs;
    EXPECT(lastSeek > 0);
    if (seekWindow) seekWindow->cancelPointerCapture();
    EXPECT_EQ(seek.requestSeekMs, lastSeek);
    EXPECT(seekWindow && !seekWindow->hasPointerCapture());

    ot::ui::ShellState volume;
    volume.windowWidth = 1280;
    volume.windowHeight = 800;
    volume.route = ot::ui::Route::Settings;
    auto* volumeWindow = ot::ui::shellUiWindow(volume);
    if (volumeWindow) volumeWindow->runLayout();
    auto* volumeSlider = findControlByTooltip<ot::ui::Slider>(volume, L"settings.playback.volume");
    EXPECT(volumeSlider != nullptr);
    snapRetainedWidgetIntoView(volumeSlider);
    const auto sliderRect = volumeSlider ? volumeSlider->toWindow(volumeSlider->rect()) : ot::gfx::Rect{};
    EXPECT(volumeWindow && volumeSlider && volumeWindow->mouseDown({sliderRect.left + 8.0f, sliderRect.cy()}));
    if (volumeWindow) volumeWindow->mouseMove({sliderRect.right - 8.0f, sliderRect.cy()});
    const int lastVolume = volume.volumePercent;
    EXPECT(lastVolume > 0 && lastVolume != 70);
    if (volumeWindow) volumeWindow->cancelPointerCapture();
    EXPECT_EQ(volume.volumePercent, lastVolume);
    EXPECT(volumeWindow && !volumeWindow->hasPointerCapture());
}

void testEqualizerKeyboardFocusGridAndGain() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Equalizer;
    EXPECT(focusControlByTooltip(state, L"equalizer.band.6"));
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right, true}));
    EXPECT_EQ(state.eqGainsDb[6], 0.5f);
    EXPECT(state.requestEqSettingsChange);
}

void testDownloadKeyboardFocusRows() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    state.downloads = {{41, L"First", L"Running", L"", 0.4f, true},
                       {42, L"Second", L"Queued", L"", 0.0f, true}};
    EXPECT(activateNamedButton(state, L"Cancel", 1));
    EXPECT_EQ(state.cancelDownloadId, static_cast<uint64_t>(42));
}

void testKeyboardFocusScrollsSearchLibraryAndDownloads() {
    const auto key = [](ot::ui::ShellState& state, ot::ui::ShellKey value) {
        return handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, value});
    };

    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"test";
    search.searchFilter = ot::ui::SearchFilterMode::YouTubeSongs;
    for (int i = 0; i < 24; ++i)
        search.searchResults.push_back({std::to_string(i), L"Track", L"Artist", L"3:00", 180'000});
    EXPECT(focusFirstRetainedTextBox(search));
    EXPECT(retainedTextInputFocused(search));
    EXPECT(key(search, ot::ui::ShellKey::Down));
    for (int i = 0; i < 15; ++i) EXPECT(key(search, ot::ui::ShellKey::Down));
    EXPECT(search.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(search, 1.0f / 60.0f);
    EXPECT(search.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].offset > 0.0f);
    EXPECT(handleShellTestInput(
        search, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter, true}));
    EXPECT_EQ(search.requestQueueVideoId, std::string("15"));

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    library.libraryTab = ot::ui::LibraryTab::History;
    library.libraryViewMode = ot::ui::LibraryViewMode::List;
    for (int i = 0; i < 24; ++i) library.libraryHistory.push_back({L"Track", L"Artist", L"Album"});
    for (int i = 0; i < 26; ++i) EXPECT(key(library, ot::ui::ShellKey::Tab));
    for (int i = 0; i < 12; ++i) EXPECT(key(library, ot::ui::ShellKey::Down));
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(library, 1.0f / 60.0f);
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].offset > 0.0f);
    EXPECT(key(library, ot::ui::ShellKey::Up));

    ot::ui::ShellState downloads;
    downloads.route = ot::ui::Route::Downloads;
    for (uint64_t i = 0; i < 24; ++i)
        downloads.downloads.push_back({100 + i, L"Track", L"Queued", L"", 0.0f, true});
    auto* downloadWindow = ot::ui::shellUiWindow(downloads);
    auto* firstCancel = findPageControl<ot::ui::Button>(downloads, [](const auto& b) { return b.label() == L"Cancel"; });
    EXPECT(downloadWindow && firstCancel);
    if (downloadWindow && firstCancel) downloadWindow->focusByKeyboard(firstCancel);
    for (int i = 0; i < 12; ++i) EXPECT(key(downloads, ot::ui::ShellKey::Down));
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(downloads, 1.0f / 60.0f);
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].offset > 0.0f);
    EXPECT(key(downloads, ot::ui::ShellKey::Enter));
    EXPECT_EQ(downloads.cancelDownloadId, static_cast<uint64_t>(112));
}

void testDownloadsKeyboardInputField() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    EXPECT(focusFirstRetainedTextBox(state));
    EXPECT(retainedTextInputFocused(state));
    EXPECT(state.youtubeUrlFocused);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'x', ot::ui::ShellKey::Other}));
    EXPECT(state.youtubeUrl == L"x");
}

void testLocalFilesRetainedBrowsingFilteringPlaybackAndFocus() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LocalFiles;
    state.localFilesLoaded = true;
    state.localFilesFolders = {L"C:\\Music"};
    for (int i = 0; i < 24; ++i) {
        ot::ui::LocalFileTrackState track;
        track.id = "local-" + std::to_string(i);
        track.path = i < 12
            ? L"C:\\Music\\Sub\\Track " + std::to_wstring(i) + L".mp3"
            : L"C:\\Music\\Track " + std::to_wstring(i) + L".mp3";
        track.title = L"Track " + std::to_wstring(i);
        track.artist = i % 2 == 0 ? L"Artist A" : L"Artist B";
        track.album = i < 12 ? L"Album A" : L"Album B";
        track.durationMs = 180'000;
        state.localFileTracks.push_back(std::move(track));
    }

    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    window->runLayout();
    EXPECT(focusFirstRetainedTextBox(state));
    EXPECT(state.localFilesFilterFocused);
    for (wchar_t ch : std::wstring_view(L"Track"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.localFilesFilter, std::wstring(L"Track"));
    EXPECT(retainedTextInputFocused(state));

    EXPECT(clickPageButton(state, L"Albums"));
    EXPECT(state.localFilesTab == ot::ui::LocalFilesTab::Albums);
    auto* groups = findPageControl<ot::ui::Grid>(state, [](const auto&) { return true; });
    EXPECT(groups != nullptr);
    EXPECT(groups && groups->children().size() >= 2);
    if (groups && !groups->children().empty()) {
        auto* first = groups->children().front().get();
        EXPECT(first->rect().width() > 0.0f && first->rect().height() > 0.0f);
        EXPECT(clickRetainedRect(state, first, {0, 0, first->rect().width(), first->rect().height()}));
        EXPECT(!state.localFilesSelectedGroup.empty());
        EXPECT(clickTrackTableRow(state, 0));
        EXPECT(!state.requestPlaybackPath.empty());
    }

    EXPECT(clickPageButton(state, L"Folders"));
    EXPECT(state.localFilesTab == ot::ui::LocalFilesTab::Folders);
    EXPECT(clickPageButton(state, L"Music"));
    EXPECT_EQ(state.localFilesCurrentFolder, std::wstring(L"C:\\Music"));
    EXPECT(clickPageButton(state, L"sub"));
    EXPECT_EQ(state.localFilesCurrentFolder, std::wstring(L"C:\\Music\\sub"));
    EXPECT(clickTrackTableRow(state, 0));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Sub\\Track 0.mp3"));

    EXPECT(clickPageButton(state, L"Songs"));
    auto* table = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    EXPECT(table != nullptr);
    EXPECT(table && table->model().size() == 24);
    if (table) window->focusByKeyboard(table);
    for (int i = 0; i < 14; ++i)
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LocalFiles)].targetOffset > 0.0f);
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::LocalFiles)].offset > 0.0f);
}

void testLocalFilesUnknownAlbumAndArtistGroupsRemainPlayable() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LocalFiles;
    ot::ui::LocalFileTrackState track;
    track.id = "local-unknown-metadata";
    track.path = L"C:\\Music\\Unknown.mp3";
    track.title = L"Unknown metadata track";
    state.localFileTracks.push_back(std::move(track));

    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    window->runLayout();

    EXPECT(clickPageButton(state, L"Albums"));
    EXPECT(clickPageButton(state, L"Unknown Album"));
    auto* albumTable = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    EXPECT(albumTable != nullptr);
    EXPECT(albumTable && albumTable->model().size() == 1);

    EXPECT(clickPageButton(state, L"Artists"));
    EXPECT(clickPageButton(state, L"Unknown Artist"));
    auto* artistTable = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    EXPECT(artistTable != nullptr);
    EXPECT(artistTable && artistTable->model().size() == 1);
}

void testLocalFilesGroupGridCapsAndFiltersLargeLibraries() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LocalFiles;
    state.localFilesTab = ot::ui::LocalFilesTab::Albums;
    for (int i = 0; i < 305; ++i) {
        ot::ui::LocalFileTrackState track;
        track.id = "local-album-" + std::to_string(i);
        track.path = L"C:\\Music\\Album " + std::to_wstring(i) + L".mp3";
        track.title = L"Track " + std::to_wstring(i);
        track.artist = L"Artist " + std::to_wstring(i);
        track.album = L"Album " + std::to_wstring(i);
        state.localFileTracks.push_back(std::move(track));
    }

    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    window->runLayout();
    auto* groups = findPageControl<ot::ui::Grid>(state, [](const auto&) { return true; });
    EXPECT(groups != nullptr);
    EXPECT(groups && groups->children().size() == 300);
    EXPECT(findPageControl<ot::ui::Label>(state, [](const auto& label) {
        return label.text() == L"First 300 groups shown. Narrow the filter to find more.";
    }) != nullptr);

    state.localFilesFilter = L"Album 304";
    ot::ui::syncShellWindow(*window, state);
    groups = findPageControl<ot::ui::Grid>(state, [](const auto&) { return true; });
    EXPECT(groups != nullptr);
    EXPECT(groups && groups->children().size() == 1);
    EXPECT(clickPageButton(state, L"Album 304"));
    auto* table = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    EXPECT(table != nullptr);
    EXPECT(table && table->model().size() == 1);
}

void testLocalFilesAlbumGroupsUseAlbumArtistIdentity() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LocalFiles;
    state.localFilesTab = ot::ui::LocalFilesTab::Albums;
    for (int i = 0; i < 2; ++i) {
        ot::ui::LocalFileTrackState track;
        track.id = i == 0 ? "local-compilation-a" : "local-compilation-b";
        track.path = i == 0 ? L"C:\\Music\\A.mp3" : L"C:\\Music\\B.mp3";
        track.title = i == 0 ? L"Song A" : L"Song B";
        track.artist = i == 0 ? L"Performer A" : L"Performer B";
        track.album = L"Shared Album Title";
        track.albumArtist = i == 0 ? L"Album Artist A" : L"Album Artist B";
        state.localFileTracks.push_back(std::move(track));
    }

    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    window->runLayout();
    auto* groups = findPageControl<ot::ui::Grid>(state, [](const auto&) { return true; });
    EXPECT(groups && groups->children().size() == 2);
    if (!groups || groups->children().size() != 2) return;

    auto* second = groups->children()[1].get();
    EXPECT(clickRetainedRect(state, second, second->rect()));
    EXPECT_EQ(state.localFilesSelectedGroupArtist, std::wstring(L"Album Artist B"));
    auto* table = findPageControl<ot::ui::TrackTable>(state, [](const auto&) { return true; });
    EXPECT(table && table->model().size() == 1);
    EXPECT(table && table->model().row(0) && table->model().row(0)->id == "local-compilation-b");
}

void testCompactLocalFilesAndDownloadsHeaderGeometry() {
    ot::ui::ShellState local;
    local.windowWidth = 540;
    local.windowHeight = 720;
    local.route = ot::ui::Route::LocalFiles;
    local.localFilesLoaded = true;
    local.localFilesFolders = {L"C:\\Music"};
    auto* localWindow = ot::ui::shellUiWindow(local);
    EXPECT(localWindow != nullptr);
    if (localWindow) localWindow->runLayout();
    auto* addFolder = findPageControl<ot::ui::Button>(local, [](const auto& b) { return b.label() == L"+  Add Music Folder"; });
    auto* rescan = findPageControl<ot::ui::Button>(local, [](const auto& b) { return b.label() == L"Rescan"; });
    auto* filter = findPageControl<ot::ui::TextBox>(local, [](const auto&) { return true; });
    EXPECT(addFolder && rescan && filter);
    if (addFolder && rescan && filter) {
        EXPECT(addFolder->rect().width() > 0.0f && addFolder->rect().height() > 0.0f);
        EXPECT(rescan->rect().width() > 0.0f && rescan->rect().height() > 0.0f);
        EXPECT(addFolder->rect().right <= rescan->rect().left);
        EXPECT(filter->rect().width() > 0.0f && filter->rect().height() > 0.0f);
    }

    ot::ui::ShellState downloads;
    downloads.windowWidth = 540;
    downloads.windowHeight = 720;
    downloads.route = ot::ui::Route::Downloads;
    auto* downloadsWindow = ot::ui::shellUiWindow(downloads);
    EXPECT(downloadsWindow != nullptr);
    if (downloadsWindow) downloadsWindow->runLayout();
    auto* queue = findPageControl<ot::ui::Button>(downloads, [](const auto& b) { return b.label() == L"Queue link"; });
    auto* addFile = findPageControl<ot::ui::Button>(downloads, [](const auto& b) { return b.label() == L"Add local file"; });
    auto* url = findPageControl<ot::ui::TextBox>(downloads, [](const auto&) { return true; });
    EXPECT(queue && addFile && url);
    if (queue && addFile && url) {
        EXPECT(queue->rect().width() > 0.0f && addFile->rect().width() > 0.0f);
        EXPECT(queue->rect().right <= addFile->rect().left);
        EXPECT(url->rect().width() > 0.0f && url->rect().height() > 0.0f);
        EXPECT(url->rect().bottom <= queue->rect().top);
    }
}

void testDownloadsRetryAndCompletedPlaybackActions() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    ot::ui::DownloadRowState failed;
    failed.id = 81;
    failed.title = L"Retry me";
    failed.status = L"Failed";
    failed.detail = L"Temporary source error";
    failed.canRetry = true;
    state.downloads.push_back(failed);
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (window) window->runLayout();
    auto* retry = findPageControl<ot::ui::Button>(state, [](const auto& b) { return b.label() == L"Retry"; });
    EXPECT(retry && retry->focusable && retry->rect().height() > 0.0f);
    EXPECT(clickPageButton(state, L"Retry"));
    EXPECT_EQ(state.retryDownloadId, static_cast<uint64_t>(81));

    state.retryDownloadId = 0;
    state.downloads[0].canRetry = false;
    state.downloads[0].status = L"Completed";
    state.downloads[0].canPlay = true;
    state.downloads[0].filePath = L"C:\\Downloads\\Retry me.mp3";
    state.downloads[0].artist = L"Test artist";
    state.downloads[0].durationMs = 180'000;
    ot::ui::syncShellWindow(*window, state);
    EXPECT(clickPageButton(state, L"Play"));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Downloads\\Retry me.mp3"));
    EXPECT_EQ(state.requestPlaybackTitle, std::wstring(L"Retry me"));
    EXPECT_EQ(state.requestPlaybackArtist, std::wstring(L"Test artist"));
}

void testRetainedTextBoxImeCommitAndCaret() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    EXPECT(focusFirstRetainedTextBox(state));
    auto* window = ot::ui::shellUiWindow(state);
    auto* textBox = window ? dynamic_cast<ot::ui::TextBox*>(window->focusedWidget()) : nullptr;
    EXPECT(textBox != nullptr);
    if (!window || !textBox) return;

    ot::gfx::Renderer renderer;
    window->runLayout();
    ot::ui::Canvas canvas(renderer);
    textBox->paint(canvas);
    ot::gfx::Rect caret{};
    EXPECT(textBox->caretRect(caret));
    EXPECT(caret.height() > 0.0f);
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Character, 0, 0, L'\u3042', ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.query, std::wstring(L"\u3042"));
}

void testScrollWheelSpringAndSearchHitTesting() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.query = L"test";
    state.searchFilter = ot::ui::SearchFilterMode::YouTubeSongs;
    for (int i = 0; i < 20; ++i) {
        const std::string id = "result-" + std::to_string(i);
        state.searchResults.push_back({id, L"Track", L"Artist", L"3:00", 180'000});
    }

    ot::ui::ShellInput wheel;
    wheel.kind = ot::ui::ShellInputKind::Wheel;
    wheel.x = 600.0f;
    wheel.y = 300.0f;
    wheel.wheelDelta = -120;
    EXPECT(handleShellTestInput(state, wheel));
    EXPECT_EQ(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset, 480.0f);
    EXPECT(ot::ui::scrollAnimationActive(state));
    for (int i = 0; i < 60; ++i) ot::ui::advanceScrollAnimations(state, 1.0f / 60.0f);
    const auto& scroll = state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)];
    EXPECT(std::abs(scroll.offset - scroll.targetOffset) < 1.0f);
    EXPECT(!ot::ui::scrollAnimationActive(state));

    ot::ui::ShellState reducedMotion = state;
    reducedMotion.reduceMotion = true;
    reducedMotion.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].targetOffset = 320.0f;
    EXPECT(ot::ui::advanceScrollAnimations(reducedMotion, 1.0f / 60.0f));
    const auto& snappedScroll = reducedMotion.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)];
    EXPECT_EQ(snappedScroll.offset, snappedScroll.targetOffset);
    EXPECT_EQ(snappedScroll.velocity, 0.0f);

    EXPECT(activateSearchTrack(state, 3, true));
    EXPECT_EQ(state.requestQueueVideoId, std::string("result-3"));

    ot::ui::ShellState dragged;
    dragged.route = ot::ui::Route::Search;
    dragged.query = L"test";
    dragged.searchFilter = ot::ui::SearchFilterMode::YouTubeSongs;
    dragged.searchResults = state.searchResults;
    ot::ui::ShellInput down;
    down.kind = ot::ui::ShellInputKind::PointerDown;
    down.x = 1276.0f;
    down.y = 320.0f;
    EXPECT(handleShellTestInput(dragged, down));
    EXPECT(dragged.scrollThumbDragging);
    ot::ui::ShellInput move;
    move.kind = ot::ui::ShellInputKind::PointerMove;
    move.x = down.x;
    move.y = 500.0f;
    EXPECT(handleShellTestInput(dragged, move));
    EXPECT(dragged.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Search)].offset > 0.0f);
    EXPECT(handleShellTestInput(
        dragged, {ot::ui::ShellInputKind::PointerUp, down.x, move.y, 0, ot::ui::ShellKey::Other}));
    EXPECT(!dragged.scrollThumbDragging);
}

void testLibraryAndDownloadsScrollTargets() {
    ot::ui::ShellInput wheel;
    wheel.kind = ot::ui::ShellInputKind::Wheel;
    wheel.x = 600.0f;
    wheel.y = 380.0f;
    wheel.wheelDelta = -120;

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    library.libraryTab = ot::ui::LibraryTab::History;
    for (int i = 0; i < 20; ++i) library.libraryHistory.push_back({L"Track", L"Artist", L"Album"});
    EXPECT(handleShellTestInput(library, wheel));
    EXPECT(library.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);

    ot::ui::ShellState downloads;
    downloads.route = ot::ui::Route::Downloads;
    for (uint64_t i = 0; i < 20; ++i)
        downloads.downloads.push_back({i + 1, L"Track", L"Queued", L"", 0.0f, true});
    EXPECT(handleShellTestInput(downloads, wheel));
    EXPECT(downloads.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Downloads)].targetOffset > 0.0f);
}

void testCoverBackdropCurveIsBoundedAndAnimated() {
    const ot::gfx::Color bg{0.06f, 0.06f, 0.08f, 1.0f};
    const ot::gfx::Color fg{0.94f, 0.94f, 0.96f, 1.0f};
    const ot::gfx::Color fg2{0.68f, 0.70f, 0.75f, 1.0f};
    const auto band = ot::app::cover::textBand(fg, fg2, bg);
    const auto pal = ot::app::cover::paletteFrom({0.85f, 0.25f, 0.35f, 1.0f});
    const auto fitted = ot::app::cover::fit(pal, band, bg);
    std::vector<uint32_t> frame0(48 * 24, 0);
    std::vector<uint32_t> frame1(48 * 24, 0);
    ot::app::cover::renderField(frame0.data(), 48, 24, fitted, 0.0);
    ot::app::cover::renderField(frame1.data(), 48, 24, fitted, 2.5);
    bool moved = false;
    for (std::size_t i = 0; i < frame0.size(); ++i) {
        const float y = ot::app::cover::texelLuminance(frame0[i]);
        EXPECT(y >= 0.0f && y <= 1.0f);
        if (frame0[i] != frame1[i]) moved = true;
    }
    EXPECT(moved);
}

void testYouTubeSearchResultCanBeQueued() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.query = L"Song";
    state.searchResults.push_back({"dQw4w9WgXcQ", L"Song title", L"Test artist", L"3:45", 225'000});
    EXPECT(activateSearchTrack(state, 0, true));
    EXPECT_EQ(state.requestQueueVideoId, std::string("dQw4w9WgXcQ"));
    EXPECT_EQ(state.requestQueueVideoTitle, std::wstring(L"Song title"));
    EXPECT_EQ(state.requestQueueVideoArtist, std::wstring(L"Test artist"));
    EXPECT_EQ(state.requestQueueVideoDurationMs, static_cast<int64_t>(225'000));
    EXPECT(!state.searchFocused);
}

void testLibraryRecentSortToggle() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.libraryTab = ot::ui::LibraryTab::History;
    state.libraryHistory.push_back({L"Lemon", L"B Artist", L"Album"});
    state.libraryHistory.push_back({L"Apple", L"Z Artist", L"Album"});
    state.libraryHistory.push_back({L"Cherry", L"A Artist", L"Album"});
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Recent);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({2, 1, 0}));
    const auto chooseSort = [&](int item) {
        auto* window = ot::ui::shellUiWindow(state);
        EXPECT(clickPageButton(state, L"Sort"));
        window = ot::ui::shellUiWindow(state);
        auto* menu = window ? window->findOverlay<ot::ui::Menu>() : nullptr;
        EXPECT(menu != nullptr);
        if (!window || !menu) return;
        EXPECT(menu->listedItems(0) == 4);
        const auto bounds = menu->itemRect(0, item);
        const ot::ui::Point point{bounds.cx(), bounds.cy()};
        EXPECT(retainedPointer(state, point, ot::ui::ShellInputKind::PointerDown));
        EXPECT(retainedPointer(state, point, ot::ui::ShellInputKind::PointerUp));
    };
    chooseSort(1);
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::RecentlyAdded);
    chooseSort(2);
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Track);
    EXPECT(state.requestLibraryPreferencesChange);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({1, 2, 0}));
    EXPECT(clickLibraryCell(state, 0));
    EXPECT_EQ(state.libraryHighlightTrack, std::wstring(L"Apple"));
    chooseSort(3);
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Artist);
    EXPECT(ot::ui::libraryHistoryOrder(state) == std::vector<std::size_t>({2, 0, 1}));
    EXPECT(clickLibraryCell(state, 0));
    EXPECT_EQ(state.libraryHighlightTrack, std::wstring(L"Cherry"));
    chooseSort(0);
    EXPECT(state.librarySortMode == ot::ui::LibrarySortMode::Recent);
}

void testLibraryAnalyticsImportControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.libraryTab = ot::ui::LibraryTab::History;
    state.lastfmImportedCount = 5;
    state.listenBrainzImportedCount = 7;

    EXPECT(clickPageButton(state, L"Import Last.fm"));
    EXPECT(state.requestImportLastfmHistory);
    EXPECT(clickPageButton(state, L"Clear Last.fm"));
    EXPECT(state.requestClearLastfmHistory);
    EXPECT(clickPageButton(state, L"Import ListenBrainz"));
    EXPECT(state.requestImportListenBrainzHistory);
    EXPECT(clickPageButton(state, L"Clear ListenBrainz"));
    EXPECT(state.requestClearListenBrainzHistory);

    auto* username = findPageControl<ot::ui::TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"collection.listenbrainz-username";
    });
    EXPECT(username && clickRetainedRect(state, username, username->rect()));
    if (auto* window = ot::ui::shellUiWindow(state)) {
        ot::ui::syncShellWindow(*window, state);
        EXPECT(username && window->focusedWidget() == username);
    }
    EXPECT(state.listenBrainzUsernameFocused);
    for (wchar_t ch : std::wstring_view(L"testuser"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.listenBrainzUsername, std::wstring(L"testuser"));
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.listenBrainzUsernameFocused);
    EXPECT(state.requestImportListenBrainzUsername);

    EXPECT(clickPageButton(state, L"Year Review"));
    EXPECT(state.requestOpenYearReview);
}

void testYearReviewSlideNavigationAndExports() {
    ot::ui::frame::begin(15000);
    ot::ui::ShellState state;
    state.route = ot::ui::Route::YearReview;
    state.yearReviewYear = 2026;
    for (int i = 0; i < 10; ++i)
        state.yearReviewSlides.push_back({L"SLIDE", L"Headline", L"Details"});
    state.yearReviewTracks.push_back({"spotify:track:0123456789012345678901", L"", L"Track", L"Artist", L"Album", 180'000});

    auto* window = ot::ui::shellUiWindow(state);
    if (window) window->runLayout();
    auto* next = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Next";
    });
    EXPECT(next && next->focusable && next->rect().height() == 40.0f);
    EXPECT(activatePageButtonByKeyboard(state, L"Next"));
    EXPECT_EQ(state.yearReviewSlide, 1);
    EXPECT(retainedKeyboardFocus(state));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(state.yearReviewSlide, 0);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::End}));
    EXPECT_EQ(state.yearReviewSlide, 9);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::PageUp}));
    EXPECT_EQ(state.yearReviewSlide, 8);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Home}));
    EXPECT_EQ(state.yearReviewSlide, 0);
    EXPECT(clickPageButton(state, L"Save local list"));
    EXPECT(state.requestYearReviewLocalExport);
    EXPECT(clickPageButton(state, L"Spotify"));
    EXPECT(state.requestYearReviewSpotifyExport);
    state.requestYearReviewSpotifyExport = false;
    state.yearReviewExportBusy = true;
    if (window) ot::ui::syncShellWindow(*window, state);
    auto* spotify = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Saving…";
    });
    EXPECT(spotify && !spotify->enabled());
    EXPECT(!clickPageButton(state, L"Saving…"));
    EXPECT(!state.requestYearReviewSpotifyExport);
    EXPECT(handleShellTestInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(state.route == ot::ui::Route::Library);
}

void testStatsAndNewReleasesRetainedPages() {
    ot::ui::frame::begin(16000);
    ot::ui::ShellState stats;
    stats.windowWidth = 1440;
    stats.windowHeight = 1000;
    stats.route = ot::ui::Route::Stats;
    stats.listeningStatsRange = 2;
    stats.lastfmImportedCount = 2;
    stats.listenBrainzImportedCount = 3;
    stats.listeningStats[3].streams = 12;
    stats.listeningStats[3].topTracks.push_back(
        {L"Track A", L"Artist A", 8, 420'000, "track-a", L"Artist A", L"Album A", L"cover-a"});
    stats.listeningStats[3].topArtists.push_back(
        {L"Artist A", L"8 plays", 8, 420'000, "artist-a", L"Artist A", {}, {}});
    stats.listeningStats[3].topGenres.push_back(
        {L"Genre A", L"", 8, 420'000, "genre-a", L"", L"", L""});

    EXPECT(activatePageButtonByKeyboard(stats, L"6M"));
    EXPECT_EQ(stats.listeningStatsRange, 3);
    EXPECT(retainedKeyboardFocus(stats));
    auto* window = ot::ui::shellUiWindow(stats);
    auto* selectedRange = findPageControl<ot::ui::Button>(stats, [](const auto& button) {
        return button.label() == L"6M";
    });
    EXPECT(window && selectedRange && window->focusedWidget() == selectedRange && selectedRange->active());
    EXPECT(clickPageButton(stats, L"Import Last.fm files"));
    EXPECT(stats.requestImportLastfmHistory);
    EXPECT(clickPageButton(stats, L"Clear ListenBrainz · 3"));
    EXPECT(stats.requestClearListenBrainzHistory);
    stats.requestImportLastfmHistory = false;
    stats.analyticsImportBusy = true;
    if (window) ot::ui::syncShellWindow(*window, stats);
    auto* busyImport = findPageControl<ot::ui::Button>(stats, [](const auto& button) {
        return button.label() == L"Import Last.fm files";
    });
    EXPECT(busyImport && !busyImport->enabled());
    EXPECT(!clickPageButton(stats, L"Import Last.fm files"));
    EXPECT(!stats.requestImportLastfmHistory);
    stats.analyticsImportBusy = false;
    if (window) ot::ui::syncShellWindow(*window, stats);
    EXPECT(stats.route == ot::ui::Route::Stats);
    EXPECT(findPageControl<ot::ui::Label>(stats, [](const auto& label) {
        return label.text() == L"Listening Stats";
    }) != nullptr);

    auto* heatmap = findPageControl<ot::ui::Widget>(stats, [](const auto& widget) {
        return widget.focusable && widget.tooltip().find(L" min") != std::wstring::npos;
    });
    EXPECT(heatmap && heatmap->focusable);
    if (window && heatmap) {
        EXPECT_EQ(heatmap->focusRect().height(), 22.0f);
        window->focusByKeyboard(heatmap);
        EXPECT(handleShellTestInput(stats,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
        EXPECT_EQ(stats.listeningStatsHeatmapCursor, 1);
        EXPECT(handleShellTestInput(stats,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
        EXPECT_EQ(stats.listeningStatsHeatmapCursor, 25);
        EXPECT(handleShellTestInput(stats,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Home}));
        EXPECT_EQ(stats.listeningStatsHeatmapCursor, 24);
        EXPECT(handleShellTestInput(stats,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::End}));
        EXPECT_EQ(stats.listeningStatsHeatmapCursor, 47);
        const auto cell = heatmap->focusRect();
        EXPECT(clickRetainedRect(stats, heatmap, cell));
        EXPECT_EQ(stats.listeningStatsHeatmapCursor, 47);
        EXPECT(!window->hasPointerCapture());
    }

    auto* track = findPageControl<ot::ui::Widget>(stats, [](const auto& button) {
        return button.tooltip() == L"Track A";
    });
    auto* wideArtist = findPageControl<ot::ui::Widget>(stats, [](const auto& button) {
        return button.tooltip() == L"Artist A";
    });
    auto* wideAlbum = findPageControl<ot::ui::Widget>(stats, [](const auto& button) {
        return button.tooltip() == L"Genre A";
    });
    EXPECT(track && track->parent());
    EXPECT(wideArtist && wideAlbum && wideArtist->parent() && wideAlbum->parent());
    if (wideArtist && wideAlbum)
        EXPECT(wideAlbum->parent()->rect().left > wideArtist->parent()->rect().left);
    if (track) {
        EXPECT(track->rect().height() > 0.0f);
        window->focusByKeyboard(track);
        EXPECT(ot::ui::handleInput(stats,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
        EXPECT(stats.requestPlayTrack.active);
        EXPECT_EQ(stats.requestPlayTrack.trackId, std::string("track-a"));
        EXPECT_EQ(stats.requestPlayTrack.coverSource, std::wstring(L"cover-a"));
    }
    auto* artist = findPageControl<ot::ui::Widget>(stats, [](const auto& button) {
        return button.tooltip() == L"Artist A";
    });
    EXPECT(artist && clickRetainedRect(stats, artist, artist->rect()));
    EXPECT(stats.route == ot::ui::Route::Artist);
    EXPECT_EQ(stats.requestOpenArtistId, std::string("artist-a"));
    EXPECT(stats.artistBackRoute == ot::ui::Route::Stats);

    ot::ui::ShellState narrowStats;
    narrowStats.windowWidth = 800;
    narrowStats.windowHeight = 900;
    narrowStats.route = ot::ui::Route::Stats;
    narrowStats.listeningStats[1].streams = 1;
    narrowStats.listeningStats[1].topArtists.push_back(
        {L"Artist", L"1 play", 1, 60'000, "artist", L"Artist", {}, {}});
    narrowStats.listeningStats[1].topGenres.push_back(
        {L"Album", L"", 1, 60'000, "genre", {}, {}, {}});
    auto* narrowWindow = ot::ui::shellUiWindow(narrowStats);
    if (narrowWindow) narrowWindow->runLayout();
    auto* narrowArtist = findPageControl<ot::ui::Widget>(narrowStats, [](const auto& button) {
        return button.tooltip() == L"Artist";
    });
    auto* narrowAlbum = findPageControl<ot::ui::Widget>(narrowStats, [](const auto& button) {
        return button.tooltip() == L"Album";
    });
    EXPECT(narrowArtist && narrowAlbum && narrowArtist->parent() && narrowAlbum->parent());
    if (narrowArtist && narrowAlbum)
        EXPECT_EQ(narrowArtist->parent()->rect().left, narrowAlbum->parent()->rect().left);

    ot::ui::ShellState releases;
    releases.windowWidth = 1280;
    releases.windowHeight = 900;
    releases.route = ot::ui::Route::NewReleases;
    releases.newReleasesLoaded = true;
    releases.newReleases = {
        {"spotify:album:0123456789012345678901", "album", L"Album Release", L"Artist A", L"cover", {}},
        {"artist-b", "artist", L"Artist Release", L"New artist", {}, L"Artist Release"},
    };
    auto* releaseWindow = ot::ui::shellUiWindow(releases);
    EXPECT(releaseWindow != nullptr);
    if (releaseWindow) releaseWindow->runLayout();
    auto* albumCard = findPageControl<ot::ui::Widget>(releases, [](const auto& widget) {
        return widget.tooltip().find(L"Album Release") != std::wstring::npos;
    });
    EXPECT(albumCard && albumCard->focusable && albumCard->rect().height() >= 276.0f);
    auto* artistCard = findPageControl<ot::ui::Widget>(releases, [](const auto& widget) {
        return widget.tooltip().find(L"Artist Release") != std::wstring::npos;
    });
    EXPECT(artistCard && artistCard->rect().height() >= 276.0f);
    if (albumCard && artistCard) {
        EXPECT_EQ(albumCard->rect().top, artistCard->rect().top);
        EXPECT(artistCard->rect().left > albumCard->rect().left);
    }
    if (albumCard) {
        releaseWindow->focusByKeyboard(albumCard);
        EXPECT(ot::ui::handleInput(releases,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
        EXPECT(releases.route == ot::ui::Route::Album);
        EXPECT_EQ(releases.requestOpenAlbumId, std::string("spotify:album:0123456789012345678901"));
        EXPECT(releases.albumBackRoute == ot::ui::Route::NewReleases);
        EXPECT(!releaseWindow->hasPointerCapture());
    }
    releases.route = ot::ui::Route::NewReleases;
    ot::ui::syncShellWindow(*releaseWindow, releases);
    artistCard = findPageControl<ot::ui::Widget>(releases, [](const auto& widget) {
        return widget.tooltip().find(L"Artist Release") != std::wstring::npos;
    });
    EXPECT(artistCard && clickRetainedRect(releases, artistCard, artistCard->rect()));
    EXPECT(releases.route == ot::ui::Route::Search);
    EXPECT_EQ(releases.query, std::wstring(L"Artist Release"));
    EXPECT(releases.searchFilter == ot::ui::SearchFilterMode::YouTubeArtists);

    ot::ui::ShellState loading;
    loading.route = ot::ui::Route::NewReleases;
    loading.newReleasesLoading = true;
    auto* loadingWindow = ot::ui::shellUiWindow(loading);
    if (loadingWindow) loadingWindow->runLayout();
    EXPECT(findPageControl<ot::ui::Spinner>(loading, [](const auto&) { return true; }) != nullptr);
    EXPECT(findPageControl<ot::ui::Label>(loading, [](const auto& label) {
        return label.text() == L"Finding new releases…";
    }) != nullptr);
    loading.newReleasesLoading = false;
    loading.newReleasesStatus = L"Catalog unavailable";
    if (loadingWindow) ot::ui::syncShellWindow(*loadingWindow, loading);
    EXPECT(findPageControl<ot::ui::Label>(loading, [](const auto& label) {
        return label.text() == L"Catalog unavailable";
    }) != nullptr);
}

void testArtistPageNavigationAndQueueAction() {
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"Artist";
    search.searchFilter = ot::ui::SearchFilterMode::YouTubeArtists;
    search.searchResults.push_back({.title = L"Artist", .artistId = "UC-artist", .kind = "artist",
                                    .browseId = "UC-artist"});
    EXPECT(clickShelf(search, 0));
    EXPECT_EQ(search.requestOpenArtistId, std::string("UC-artist"));
    EXPECT(search.route == ot::ui::Route::Artist);
    EXPECT(search.artistBackRoute == ot::ui::Route::Search);

    ot::ui::ShellState artist;
    artist.windowWidth = 1280;
    artist.windowHeight = 900;
    artist.route = ot::ui::Route::Artist;
    artist.artistBackRoute = ot::ui::Route::Library;
    artist.artistId = "UC-artist";
    artist.artistName = L"Artist";
    artist.artistTopTracks.push_back({"yt:video", "video", L"Track", L"Album", 180'000});
    EXPECT(activateMenuChoice(artist, L"More", 0));
    EXPECT(artist.requestArtistPlayNextTopTracks);
    EXPECT(clickPageButton(artist, L"Back"));
    EXPECT(artist.route == ot::ui::Route::Library);

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    library.libraryTab = ot::ui::LibraryTab::Artists;
    library.libraryHistory.push_back({.track = L"Everything in Its Right Place", .artist = L"Radiohead"});
    EXPECT(clickLibraryCell(library, 0));
    EXPECT(library.route == ot::ui::Route::Artist);
    EXPECT_EQ(library.requestOpenArtistName, std::wstring(L"Radiohead"));
    EXPECT(library.artistBackRoute == ot::ui::Route::Library);

    ot::ui::ShellState nowPlaying;
    nowPlaying.route = ot::ui::Route::NowPlaying;
    nowPlaying.playbackActive = true;
    nowPlaying.nowPlayingArtist = L"Radiohead";
    nowPlaying.nowPlayingTitle = L"Everything in Its Right Place";
    EXPECT(clickNow(nowPlaying, nowLayout(nowPlaying).artist));
    EXPECT(nowPlaying.route == ot::ui::Route::Artist);
    EXPECT_EQ(nowPlaying.requestOpenArtistName, std::wstring(L"Radiohead"));
    EXPECT(nowPlaying.artistBackRoute == ot::ui::Route::NowPlaying);

    ot::ui::ShellState similar;
    similar.windowWidth = 1280;
    similar.windowHeight = 900;
    similar.route = ot::ui::Route::Artist;
    similar.artistId = "UC-current";
    similar.artistBackRoute = ot::ui::Route::Search;
    similar.artistSimilar.push_back(L"Air");
    auto* similarShelf = findPageControl<ot::ui::ShelfTrack>(similar, [](const auto& shelf) {
        const auto r = shelf.cardRect(0);
        return shelf.cardAt({r.cx(), r.top + 20}) == 0;
    });
    auto* similarWindow = ot::ui::shellUiWindow(similar);
    EXPECT(similarShelf && similarWindow);
    if (similarShelf && similarWindow) {
        similarWindow->focusByKeyboard(similarShelf);
        EXPECT(similarWindow->keyDown(VK_RETURN));
    }
    EXPECT_EQ(similar.requestOpenArtistName, std::wstring(L"Air"));
    EXPECT(similar.artistBackRoute == ot::ui::Route::Search);
}

void testProfileRouteLoadsAndOpensPlaylist() {
    ot::ui::ShellState nav;
    nav.route = ot::ui::Route::Settings;
    EXPECT(activateControlByTooltip(nav, L"settings.profile"));
    EXPECT(nav.route == ot::ui::Route::Profile);
    EXPECT(nav.requestLoadProfile);

    ot::ui::ShellState profile;
    profile.route = ot::ui::Route::Profile;
    profile.profileName = L"Me";
    profile.profilePlaylists.push_back({"spotify:playlist:test", L"Public playlist", L"Me", L"", 12});
    EXPECT(clickPageButton(profile, L"Public playlist"));
    EXPECT(profile.route == ot::ui::Route::Album);
    EXPECT(profile.albumBackRoute == ot::ui::Route::Profile);
    EXPECT_EQ(profile.requestOpenAlbumId, std::string("spotify:playlist:test"));
}

void testTrackCreditsRouteFromNowPlaying() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.nowPlayingTitle = L"Fixture Song";
    state.nowPlayingArtist = L"Fixture Artist";
    state.nowPlayingAlbum = L"Fixture Album";
    state.currentTrackId = "local:fixture";
    EXPECT(clickNow(state, nowLayout(state).actions[9]));
    EXPECT(state.route == ot::ui::Route::TrackInfo);
    EXPECT(state.requestOpenTrackInfo);
    EXPECT(state.trackInfoLoading);
    EXPECT_EQ(state.trackInfoBackRoute, ot::ui::Route::NowPlaying);
    EXPECT_EQ(state.trackInfoTitle, std::wstring(L"Fixture Song"));
    EXPECT(clickPageButton(state, L"Back"));
    EXPECT(state.route == ot::ui::Route::NowPlaying);
}

void testRetainedArtistAndTrackInfoPages() {
    using namespace ot::ui;
    frame::begin(42'000.0);

    ShellState artist;
    artist.windowWidth = 1280;
    artist.windowHeight = 900;
    artist.route = Route::Artist;
    artist.artistId = "UC-retained-artist";
    artist.artistName = L"Retained Artist";
    artist.artistCountry = L"United Kingdom";
    artist.artistMonthlyListeners = 123456;
    artist.artistBio = L"A source-backed biography used to verify retained wrapping and scrolling.";
    for (int i = 0; i < 32; ++i) {
        artist.artistTopTracks.push_back({"yt:id-" + std::to_string(i), "video-" + std::to_string(i),
            L"Track " + std::to_wstring(i), L"Album " + std::to_wstring(i % 4), 180'000 + i * 1000});
    }
    artist.artistAlbums.push_back({"album-id-1234567890123456", L"First Album", L"2024", L""});
    artist.artistSingles.push_back({"single-id", L"First Single", L"2025", L""});
    artist.artistSimilar = {L"Similar One", L"Similar Two"};
    artist.artistEvents = {L"London · 2026-06-01", L"Manchester · 2026-06-03"};

    auto* artistWindow = shellUiWindow(artist);
    EXPECT(artistWindow != nullptr);
    if (!artistWindow) return;
    artistWindow->runLayout();
    auto* artistHeader = findPageControl<CollapsingHeader>(artist, [](const auto&) { return true; });
    auto* artistTable = findPageControl<TrackTable>(artist, [](const auto&) { return true; });
    EXPECT(artistHeader != nullptr);
    EXPECT(artistTable && artistTable->model().size() == 5);
    EXPECT(pageScrollSurface(artist, Route::Artist) == ScrollSurface::Artist);
    EXPECT(artistHeader && artistHeader->header().coverSlot().width() == 104.f);
    EXPECT(artistHeader && artistHeader->page().maxScroll() > 0.0f);
    EXPECT(activateMenuChoice(artist, L"More", 0));
    EXPECT(artist.requestArtistPlayNextTopTracks);
    artist.requestArtistPlayNextTopTracks = false;
    EXPECT(clickTrackTableRow(artist, 0));
    EXPECT(artist.requestPlayTrack.active);
    EXPECT_EQ(artist.requestPlayTrack.videoId, std::string("video-0"));

    // Same-count artist updates rebuild the table while preserving focus and the current scroll position.
    artist.requestPlayTrack = {};
    artistTable = findPageControl<TrackTable>(artist, [](const auto&) { return true; });
    if (artistHeader) artistHeader->page().scrollTo(180.0f, false);
    syncShellWindow(*artistWindow, artist);
    EXPECT(artist.scrolls[static_cast<std::size_t>(ScrollSurface::Artist)].offset > 0.0f);
    auto* tableToFocus = findPageControl<TrackTable>(artist, [](const auto&) { return true; });
    EXPECT(tableToFocus != nullptr);
    if (tableToFocus) artistWindow->focusByKeyboard(tableToFocus);
    artist.artistTopTracks[0].title = L"Updated Track 0";
    syncShellWindow(*artistWindow, artist);
    artistTable = findPageControl<TrackTable>(artist, [](const auto&) { return true; });
    EXPECT(artistTable && artistTable->model().row(0) && artistTable->model().row(0)->title == L"Updated Track 0");
    EXPECT(artistWindow->focusedWidget() == artistTable);
    artist.scrolls[static_cast<std::size_t>(ScrollSurface::Artist)].offset = 96.0f;
    artist.scrolls[static_cast<std::size_t>(ScrollSurface::Artist)].targetOffset = 96.0f;
    syncShellWindow(*artistWindow, artist);
    artistHeader = findPageControl<CollapsingHeader>(artist, [](const auto&) { return true; });
    EXPECT(artistHeader && std::abs(artistHeader->page().scrollY() - 96.0f) < 0.01f);

    // A data refresh during a captured row press cancels capture before replacing that widget.
    artistTable = findPageControl<TrackTable>(artist, [](const auto&) { return true; });
    if (artistTable) {
        const auto row = artistTable->rowRect(0);
        const auto cols = artistTable->columnLayout();
        const float x = cols.title + (std::min)(20.0f, cols.titleW * 0.5f);
        const Rect pressRect = artistTable->toWindow({x - 2, row.top + 1, x + 2, row.bottom - 1});
        const Point down{pressRect.cx(), pressRect.cy()};
        EXPECT(retainedPointer(artist, down, ShellInputKind::PointerDown));
        EXPECT(artistWindow->hasPointerCapture());
        artist.artistTopTracks[0].title = L"Refresh during press";
        syncShellWindow(*artistWindow, artist);
        EXPECT(!artistWindow->hasPointerCapture());
        retainedPointer(artist, {down.x, down.y}, ShellInputKind::PointerUp);
        EXPECT(!artist.requestPlayTrack.active);
    }

    ShellState release;
    release.windowWidth = 1280;
    release.windowHeight = 900;
    release.route = Route::Artist;
    release.artistId = "UC-release";
    release.artistName = L"Release Artist";
    release.artistAlbums.push_back({"album-id-1234567890123456", L"Open Album", L"2024", L""});
    EXPECT(clickShelf(release, 0));
    EXPECT(release.route == Route::Album);
    EXPECT_EQ(release.requestOpenAlbumId, std::string("album-id-1234567890123456"));
    EXPECT_EQ(release.albumBackRoute, Route::Artist);

    ShellState failedArtist;
    failedArtist.windowWidth = 1280;
    failedArtist.windowHeight = 900;
    failedArtist.route = Route::Artist;
    failedArtist.artistId = "lookup:Air";
    failedArtist.artistName = L"Air";
    failedArtist.artistStatus = L"No matching artist was found.";
    EXPECT(clickPageButton(failedArtist, L"Retry"));
    EXPECT_EQ(failedArtist.requestOpenArtistName, std::wstring(L"Air"));
    EXPECT(failedArtist.artistLoading);

    ShellState keyboardArtistRetry;
    keyboardArtistRetry.windowWidth = 1280;
    keyboardArtistRetry.windowHeight = 900;
    keyboardArtistRetry.route = Route::Artist;
    keyboardArtistRetry.artistId = "UC-keyboard-failure";
    keyboardArtistRetry.artistName = L"Keyboard Artist";
    keyboardArtistRetry.artistLoading = false;
    keyboardArtistRetry.artistStatus = L"Artist lookup failed.";
    EXPECT(activatePageButtonByKeyboard(keyboardArtistRetry, L"Retry"));
    EXPECT_EQ(keyboardArtistRetry.requestOpenArtistId, std::string("UC-keyboard-failure"));
    EXPECT(keyboardArtistRetry.artistLoading);

    ShellState trackInfo;
    trackInfo.windowWidth = 1280;
    trackInfo.windowHeight = 900;
    trackInfo.route = Route::TrackInfo;
    trackInfo.trackInfoBackRoute = Route::NowPlaying;
    trackInfo.trackInfoTitle = L"Fixture Song";
    trackInfo.trackInfoArtist = L"Fixture Artist";
    trackInfo.trackInfoAlbum = L"Fixture Album";
    trackInfo.trackInfoLoading = true;
    auto* trackInfoWindow = shellUiWindow(trackInfo);
    EXPECT(trackInfoWindow != nullptr);
    if (!trackInfoWindow) return;
    EXPECT(findPageControl<Spinner>(trackInfo, [](const auto&) { return true; }) != nullptr);
    EXPECT(pageScrollSurface(trackInfo, Route::TrackInfo) == ScrollSurface::TrackInfo);
    trackInfo.trackInfoLoading = false;
    trackInfo.trackInfoProvider = L"MusicBrainz";
    for (int i = 0; i < 13; ++i)
        trackInfo.trackCredits.push_back({L"PERFORMER", L"Credit " + std::to_wstring(i), L"vocals"});
    for (int i = 0; i < 4; ++i)
        trackInfo.geniusFacts.push_back({L"Fact " + std::to_wstring(i), L"Fixture Artist", L"A lyric snippet for the retained facts page."});
    syncShellWindow(*trackInfoWindow, trackInfo);
    trackInfoWindow->runLayout();
    EXPECT(findPageControl<Label>(trackInfo, [](const auto& label) { return label.text() == L"Credit 0"; }) != nullptr);
    EXPECT(findPageControl<Label>(trackInfo, [](const auto& label) { return label.text() == L"Fact 0"; }) != nullptr);
    trackInfo.trackCredits[0].name = L"Updated Credit";
    trackInfo.geniusFacts[0].snippet = L"Updated Genius snippet";
    syncShellWindow(*trackInfoWindow, trackInfo);
    EXPECT(findPageControl<Label>(trackInfo, [](const auto& label) { return label.text() == L"Updated Credit"; }) != nullptr);
    EXPECT(findPageControl<Label>(trackInfo, [](const auto& label) { return label.text() == L"Updated Genius snippet"; }) != nullptr);
    trackInfo.trackInfoStatus = L"Credits lookup: temporary catalog failure";
    syncShellWindow(*trackInfoWindow, trackInfo);
    EXPECT(clickPageButton(trackInfo, L"Retry"));
    EXPECT(trackInfo.requestOpenTrackInfo && trackInfo.trackInfoLoading);
    trackInfo.requestOpenTrackInfo = false;
    EXPECT(clickPageButton(trackInfo, L"Back"));
    EXPECT(trackInfo.route == Route::NowPlaying);

    ShellState keyboardTrackInfoRetry;
    keyboardTrackInfoRetry.windowWidth = 1280;
    keyboardTrackInfoRetry.windowHeight = 900;
    keyboardTrackInfoRetry.route = Route::TrackInfo;
    keyboardTrackInfoRetry.trackInfoTitle = L"Keyboard Fixture";
    keyboardTrackInfoRetry.trackInfoStatus = L"Credits request failed.";
    EXPECT(activatePageButtonByKeyboard(keyboardTrackInfoRetry, L"Retry"));
    EXPECT(keyboardTrackInfoRetry.requestOpenTrackInfo && keyboardTrackInfoRetry.trackInfoLoading);

    ShellState keyboardTrackInfoBack;
    keyboardTrackInfoBack.windowWidth = 1280;
    keyboardTrackInfoBack.windowHeight = 900;
    keyboardTrackInfoBack.route = Route::TrackInfo;
    keyboardTrackInfoBack.trackInfoBackRoute = Route::Search;
    keyboardTrackInfoBack.trackInfoTitle = L"Keyboard Fixture";
    EXPECT(activatePageButtonByKeyboard(keyboardTrackInfoBack, L"Back"));
    EXPECT(keyboardTrackInfoBack.route == Route::Search);

    frame::begin(42'100.0);
}

void testSmartListsAndStationMixInputs() {
    ot::ui::frame::begin(42'200.0);
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("smart-lists", &recognized) == ot::ui::Route::SmartLists && recognized);
    EXPECT(ot::ui::routeFromName("station-mix", &recognized) == ot::ui::Route::StationMix && recognized);
    EXPECT(ot::ui::routeFromName("Artist", &recognized) == ot::ui::Route::Artist && recognized);
    EXPECT(ot::ui::routeFromName("Liked", &recognized) == ot::ui::Route::LikedSongs && recognized);
    EXPECT(ot::ui::routeFromName("Playlist", &recognized) == ot::ui::Route::Playlists && recognized);
    EXPECT(ot::ui::routeFromName("Radio", &recognized) == ot::ui::Route::Radio && recognized);
    EXPECT(ot::ui::routeFromName("Stats", &recognized) == ot::ui::Route::Stats && recognized);
    EXPECT(ot::ui::routeFromName("Blend", &recognized) == ot::ui::Route::Social && recognized);

    ot::ui::ShellState library;
    library.route = ot::ui::Route::Library;
    library.libraryTab = ot::ui::LibraryTab::History;
    EXPECT(clickPageButton(library, L"Smart Lists"));
    EXPECT(library.route == ot::ui::Route::SmartLists);

    ot::ui::ShellState radioNavigation;
    radioNavigation.route = ot::ui::Route::Radio;
    EXPECT(clickPageButton(radioNavigation, L"Smart Lists"));
    EXPECT(radioNavigation.route == ot::ui::Route::SmartLists);
    EXPECT(!radioNavigation.routeTransitionDirectionExplicit);

    ot::ui::ShellState loadingRadio;
    loadingRadio.route = ot::ui::Route::Radio;
    loadingRadio.radioLoading = true;
    EXPECT(clickPageButton(loadingRadio, L"Rock"));
    EXPECT_EQ(loadingRadio.radioActiveTag, std::wstring(L"rock"));
    EXPECT(!loadingRadio.requestRadioSearch);

    ot::ui::ShellState rules;
    rules.route = ot::ui::Route::SmartLists;
    rules.smartRuleLists.push_back(ot::core::makeDefault("repeat", "Repeated tracks"));
    rules.smartListSelectedIndex = 0;
    EXPECT(clickPageButton(rules, L"Create smart list"));
    EXPECT(rules.requestSmartListAdd);
    EXPECT(clickPageButton(rules, L"Add All group"));
    EXPECT(rules.requestSmartListToggleGroup);
    EXPECT(!rules.smartListAnyGroup);
    rules.requestSmartListToggleGroup = false;
    EXPECT(clickPageButton(rules, L"Add Any group"));
    EXPECT(rules.requestSmartListToggleGroup);
    EXPECT(rules.smartListAnyGroup);
    auto* ruleValue = findPageControl<ot::ui::TextBox>(rules, [](const auto& box) {
        return box.tooltip() == L"smartlist.value";
    });
    EXPECT(ruleValue && clickRetainedRect(rules, ruleValue, ruleValue->rect()));
    EXPECT(rules.smartListValueFocused);
    for (wchar_t ch : std::wstring_view(L"3"))
        EXPECT(handleShellTestInput(rules, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(rules, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(rules.requestSmartListAddRule);

    ot::ui::ShellState station;
    station.route = ot::ui::Route::StationMix;
    auto* stationArtist = findPageControl<ot::ui::TextBox>(station, [](const auto& box) {
        return box.tooltip() == L"stationmix.artist";
    });
    EXPECT(stationArtist && clickRetainedRect(station, stationArtist, stationArtist->rect()));
    for (wchar_t ch : std::wstring_view(L"Radiohead"))
        EXPECT(handleShellTestInput(station, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                             ot::ui::ShellKey::Other}));
    EXPECT_EQ(station.stationMixArtist, std::wstring(L"Radiohead"));
    EXPECT(clickPageButton(station, L"Find"));
    EXPECT(station.requestStationMixSearch);
    auto* discovery = findPageControl<ot::ui::Slider>(station, [](const auto&) { return true; });
    EXPECT(discovery != nullptr);
    if (discovery) {
        EXPECT(clickRetainedRect(station, discovery, discovery->rect()));
        auto bounds = discovery->toWindow(discovery->rect());
        const ot::ui::Point target{bounds.left + bounds.width() * 0.82f, bounds.cy()};
        EXPECT(retainedPointer(station, target, ot::ui::ShellInputKind::PointerDown));
        EXPECT(retainedPointer(station, target, ot::ui::ShellInputKind::PointerUp));
    }
    EXPECT(station.stationMixDiscovery > 45);
    EXPECT(clickPageButton(station, L"Generate station"));
    EXPECT(station.requestStationMixGenerate);

    auto* eraFrom = findPageControl<ot::ui::TextBox>(station, [](const auto& box) {
        return box.tooltip() == L"stationmix.era-from";
    });
    auto* eraTo = findPageControl<ot::ui::TextBox>(station, [](const auto& box) {
        return box.tooltip() == L"stationmix.era-to";
    });
    auto* stationWindow = shellUiWindow(station);
    EXPECT(eraFrom && eraTo && stationWindow);
    if (eraFrom && eraTo && stationWindow) {
        stationWindow->focusByKeyboard(eraFrom);
        EXPECT(station.stationMixEraFromFocused);
        EXPECT(stationWindow->keyDown(VK_RETURN));
        EXPECT(stationWindow->focusedWidget() == eraTo);
        EXPECT(!station.stationMixEraFromFocused);
        EXPECT(station.stationMixEraToFocused);
    }

    ot::ui::ShellState editedMix;
    editedMix.route = ot::ui::Route::StationMix;
    editedMix.stationMixDraft.id = "saved-mix";
    editedMix.stationMixDraft.seeds.push_back({2, {}, {}, L"dream pop", {}, {}});
    editedMix.stationMixTags = L"dream pop";
    auto* savedTags = findPageControl<ot::ui::TextBox>(editedMix, [](const auto& box) {
        return box.tooltip() == L"stationmix.tags";
    });
    auto* editedMixWindow = shellUiWindow(editedMix);
    EXPECT(savedTags && editedMixWindow);
    if (savedTags && editedMixWindow) {
        EXPECT(clickRetainedRect(editedMix, savedTags, savedTags->rect()));
        EXPECT(editedMixWindow->keyDown('A', true));
        for (wchar_t ch : std::wstring_view(L"ambient"))
            EXPECT(handleShellTestInput(editedMix, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                                    ot::ui::ShellKey::Other}));
        EXPECT_EQ(editedMix.stationMixTags, std::wstring(L"ambient"));
        EXPECT(editedMix.stationMixDraftSeedsDirty);
    }
    ot::ui::frame::begin(42'216.0);
}

void testRetainedRadioSmartListsAndStationMixPages() {
    using namespace ot::ui;
    frame::begin(49'000.0);

    ShellState radio;
    radio.windowWidth = 1440;
    radio.windowHeight = 900;
    radio.route = Route::Radio;
    for (int i = 0; i < 20; ++i) {
        RadioStationUiState station;
        station.id = "retained-radio-" + std::to_string(i);
        station.name = L"Retained station " + std::to_wstring(i);
        station.country = L"United States";
        station.tags = L"jazz · live";
        station.streamUrl = "https://stream.example.test/" + std::to_string(i);
        radio.radioStations.push_back(std::move(station));
    }
    SavedStationMixUiState savedMix;
    savedMix.id = "retained-mix";
    savedMix.name = L"Night Drive";
    savedMix.seeds.push_back({2, {}, {}, L"dream pop", {}, {}});
    radio.savedStationMixes.push_back(savedMix);
    auto* radioWindow = shellUiWindow(radio);
    EXPECT(radioWindow != nullptr);
    if (!radioWindow) return;
    syncShellWindow(*radioWindow, radio);
    radio.savedStationMixes[0].name = L"Bright Ride";
    radio.savedStationMixes[0].seeds[0].name = L"ambient";
    syncShellWindow(*radioWindow, radio);
    EXPECT(findPageControl<Label>(radio, [](const auto& label) {
        return label.text() == L"Bright Ride";
    }) != nullptr);

    EXPECT(clickPageButton(radio, L"Search stations"));
    EXPECT(radio.requestRadioSearch);
    radio.requestRadioSearch = false;
    EXPECT(clickPageButton(radio, L"All Countries"));
    EXPECT(shellOverlayOpen(radio, ShellOverlayId::RadioCountryMenu));
    EXPECT(handleShellTestInput(radio, {ShellInputKind::Key, 0, 0, 0, ShellKey::Escape}));
    EXPECT(!shellOverlayOpen(radio, ShellOverlayId::RadioCountryMenu));
    EXPECT(clickPageButton(radio, L"Add custom stream"));
    EXPECT(shellOverlayOpen(radio, ShellOverlayId::RadioCustomDialog));
    EXPECT(handleShellTestInput(radio, {ShellInputKind::Key, 0, 0, 0, ShellKey::Escape}));
    EXPECT(!shellOverlayOpen(radio, ShellOverlayId::RadioCustomDialog));
    auto* favorite = findPageControl<Button>(radio, [](const auto& button) {
        return button.tooltip() == L"Favorite station" || button.label() == L"Favorite";
    });
    EXPECT(favorite && clickRetainedRect(radio, favorite, favorite->rect()));
    EXPECT_EQ(radio.requestToggleRadioFavoriteIndex, 0);
    radio.requestToggleRadioFavoriteIndex = -1;
    radio.radioHasMore = true;
    syncShellWindow(*radioWindow, radio);
    EXPECT(clickPageButton(radio, L"Load more stations"));
    EXPECT(radio.requestRadioLoadMore);

    auto* radioSearch = findPageControl<TextBox>(radio, [](const auto& box) {
        return box.tooltip() == L"radio.search";
    });
    EXPECT(radioSearch != nullptr);
    EXPECT(radioSearch && clickRetainedRect(radio, radioSearch, radioSearch->rect()));
    for (wchar_t ch : std::wstring_view(L"KEXP"))
        EXPECT(handleShellTestInput(radio, {ShellInputKind::Character, 0, 0, ch, ShellKey::Other}));
    EXPECT_EQ(radio.radioSearchQuery, std::wstring(L"KEXP"));
    EXPECT(handleShellTestInput(radio, {ShellInputKind::Key, 0, 0, 0, ShellKey::Enter}));
    EXPECT(radio.requestRadioSearch);
    auto* pop = findPageControl<Button>(radio, [](const auto& button) { return button.label() == L"Pop"; });
    auto* rock = findPageControl<Button>(radio, [](const auto& button) { return button.label() == L"Rock"; });
    EXPECT(pop && rock && pop->focusable && !rock->focusable);
    if (pop && rock) {
        radioWindow->focusByKeyboard(pop);
        EXPECT(radioWindow->keyDown(VK_RIGHT));
        EXPECT_EQ(radio.radioGenreFocusIndex, 1);
        EXPECT(radioWindow->focusedWidget() == rock);
        EXPECT(radioWindow->keyDown(VK_RETURN));
        EXPECT_EQ(radio.radioActiveTag, std::wstring(L"rock"));
        EXPECT(radio.requestRadioSearch);
    }
    syncShellWindow(*radioWindow, radio);
    auto* radioScroll = findPageControl<ScrollView>(radio, [](const auto& view) {
        return view.rect().width() > 500.0f && view.maxScroll() > 0.0f;
    });
    EXPECT(radioScroll && radioScroll->maxScroll() > 100.0f);
    if (radioScroll) {
        radioScroll->scrollTo(150.0f, false);
        EXPECT(radioScroll->scrollY() > 100.0f);
    }
    auto* latePlay = findPageControl<Button>(radio, [](const auto& button) {
        return button.tooltip() == L"Play station" || button.label() == L"Play station";
    }, 15);
    EXPECT(latePlay && clickRetainedRect(radio, latePlay, latePlay->rect()));
    EXPECT_EQ(radio.requestPlayRadioIndex, 15);
    EXPECT(radio.radioSearchFocused == false);
    radio.savedStationMixes[0].seeds[0].mbid = "saved-artist-mbid";
    syncShellWindow(*radioWindow, radio);
    EXPECT(clickPageButton(radio, L"Edit station"));
    EXPECT(radio.route == Route::StationMix);
    EXPECT_EQ(radio.stationMixDraft.seeds[0].mbid, std::string("saved-artist-mbid"));

    ShellState rules;
    rules.windowWidth = 1280;
    rules.windowHeight = 800;
    rules.route = Route::SmartLists;
    auto ruleList = ot::core::makeDefault("retained-rule", "Focus Rule List");
    ruleList.groups.push_back({false, {{"plays", "gt", "2", {}}}});
    rules.smartRuleLists.push_back(ruleList);
    rules.smartListSelectedIndex = 0;
    rules.smartListResults.push_back({"track-1", "Preview track", "Preview artist"});
    auto* rulesWindow = shellUiWindow(rules);
    EXPECT(rulesWindow != nullptr);
    if (!rulesWindow) return;
    syncShellWindow(*rulesWindow, rules);
    EXPECT(clickPageButton(rules, L"Import JSON"));
    EXPECT(rules.requestSmartListImport);
    rules.requestSmartListImport = false;
    EXPECT(clickPageButton(rules, L"Export JSON"));
    EXPECT(rules.requestSmartListExport);
    EXPECT(findPageControl<Label>(rules, [](const auto& label) {
        return label.text().find(L"Preview track") != std::wstring::npos;
    }) != nullptr);
    auto* ruleName = findPageControl<TextBox>(rules, [](const auto& box) {
        return box.tooltip() == L"smartlist.name";
    });
    auto* ruleValue = findPageControl<TextBox>(rules, [](const auto& box) {
        return box.tooltip() == L"smartlist.value";
    });
    EXPECT(ruleName && ruleValue);
    rules.windowWidth = 720;
    syncShellWindow(*rulesWindow, rules);
    EXPECT(findPageControl<TextBox>(rules, [](const auto& box) {
        return box.tooltip() == L"smartlist.value";
    }) != nullptr);

    ShellState stationMix;
    stationMix.windowWidth = 1180;
    stationMix.windowHeight = 760;
    stationMix.route = Route::StationMix;
    StationMixSeedUiState artistResult;
    artistResult.kind = 0;
    artistResult.id = "artist-result-id";
    artistResult.name = L"Payload Artist";
    artistResult.mbid = "payload-mbid-v1";
    artistResult.imageUrl = L"https://images.example.test/v1.jpg";
    stationMix.stationMixSearchResults.push_back(artistResult);
    auto* mixWindow = shellUiWindow(stationMix);
    EXPECT(mixWindow != nullptr);
    if (!mixWindow) return;
    syncShellWindow(*mixWindow, stationMix);
    stationMix.stationMixSearchResults[0].mbid = "payload-mbid-v2";
    stationMix.stationMixSearchResults[0].imageUrl = L"https://images.example.test/v2.jpg";
    syncShellWindow(*mixWindow, stationMix);
    EXPECT(clickPageButton(stationMix, L"Payload Artist"));
    EXPECT_EQ(stationMix.stationMixDraft.seeds[0].mbid, std::string("payload-mbid-v2"));
    EXPECT_EQ(stationMix.stationMixDraft.seeds[0].imageUrl, std::wstring(L"https://images.example.test/v2.jpg"));
    auto* discovery = findPageControl<Slider>(stationMix, [](const auto&) { return true; });
    EXPECT(discovery != nullptr);
    if (discovery) {
        EXPECT(discovery->rect().height() >= 24.0f);
        EXPECT(clickRetainedRect(stationMix, discovery, discovery->rect()));
        auto bounds = discovery->toWindow(discovery->rect());
        const Point target{bounds.left + bounds.width() * 0.84f, bounds.cy()};
        EXPECT(retainedPointer(stationMix, target, ShellInputKind::PointerDown));
        EXPECT(mixWindow->hasPointerCapture());
        const Point moved{bounds.left + bounds.width() * 0.92f, bounds.cy()};
        EXPECT(retainedPointer(stationMix, moved, ShellInputKind::PointerMove));
        EXPECT(mixWindow->hasPointerCapture());
        EXPECT(findPageControl<Slider>(stationMix, [](const auto&) { return true; }) == discovery);
        EXPECT(stationMix.stationMixDiscovery > 60);
        mixWindow->cancelPointerCapture();
        EXPECT(!mixWindow->hasPointerCapture());
        EXPECT(!discovery->dragging());
    }
    EXPECT(clickPageButton(stationMix, L"Generate station"));
    EXPECT(stationMix.requestStationMixGenerate);

    frame::begin(49'016.0);
}

void testServicePlaylistImportInput() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Playlists;
    EXPECT(handleShellTestInput(state,
        {ot::ui::ShellInputKind::PointerUp, 500.0f, 188.0f, 0, ot::ui::ShellKey::Other}));
    for (wchar_t ch : std::wstring_view(L"https://music.youtube.com/playlist?list=PLfixture"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch,
                                           ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.playlistImportUrl, std::wstring(L"https://music.youtube.com/playlist?list=PLfixture"));
    EXPECT(handleShellTestInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestImportPlaylistLink);
    EXPECT(!state.playlistImportUrlFocused);
}

void testLibraryPreferencesPersistInKnownMaps() {
    nlohmann::json views = {{"playlists", "grid"}, {"history", "list"}, {"native-history", "grid"}};
    nlohmann::json sorts = {{"playlists", "az"}, {"history", "recent"}, {"native-history", "artist-az"}};
    const auto loaded = ot::ui::loadLibraryPreferences(views, sorts);
    EXPECT(loaded.view == ot::ui::LibraryViewMode::Grid);
    EXPECT(loaded.sort == ot::ui::LibrarySortMode::Artist);

    ot::ui::storeLibraryPreferences(views, sorts,
        {ot::ui::LibrarySortMode::Track, ot::ui::LibraryViewMode::List});
    EXPECT_EQ(views["playlists"].get<std::string>(), std::string("grid"));
    EXPECT_EQ(views["history"].get<std::string>(), std::string("list"));
    EXPECT_EQ(views["native-history"].get<std::string>(), std::string("list"));
    EXPECT_EQ(sorts["playlists"].get<std::string>(), std::string("az"));
    EXPECT_EQ(sorts["history"].get<std::string>(), std::string("recent"));
    EXPECT_EQ(sorts["native-history"].get<std::string>(), std::string("track-az"));
    const auto reloaded = ot::ui::loadLibraryPreferences(views, sorts);
    EXPECT(reloaded.view == ot::ui::LibraryViewMode::List);
    EXPECT(reloaded.sort == ot::ui::LibrarySortMode::Track);

    nlohmann::json malformed = "not a map";
    ot::ui::storeLibraryPreferences(malformed, malformed, {});
    EXPECT(malformed.is_object());
    EXPECT(malformed.contains("native-history"));
}

void testLibraryGridListAndDirectionalFocus() {
    ot::ui::ShellState grid;
    grid.route = ot::ui::Route::Library;
    grid.libraryTab = ot::ui::LibraryTab::History;
    grid.libraryViewMode = ot::ui::LibraryViewMode::Grid;
    for (int i = 0; i < 24; ++i)
        grid.libraryHistory.push_back({L"Track " + std::to_wstring(i), L"Artist", L"Album"});

    auto* view = findPageControl<ot::ui::LibraryView>(grid, [](const auto&) { return true; });
    auto* window = ot::ui::shellUiWindow(grid);
    EXPECT(view && window && view->focusable);
    if (view && window) window->focusByKeyboard(view);
    EXPECT(handleShellTestInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT(view && view->cursorIndex() == 1);
    const int columns = view ? view->columns(view->rect().width()) : 1;
    EXPECT(handleShellTestInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Down}));
    EXPECT(view && view->cursorIndex() == 1 + columns);
    EXPECT(handleShellTestInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT(view && view->cursorIndex() == columns);
    EXPECT(handleShellTestInput(grid, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Up}));
    EXPECT(view && view->cursorIndex() == 0);

    ot::ui::ShellState toggle;
    toggle.route = ot::ui::Route::Library;
    toggle.libraryTab = ot::ui::LibraryTab::History;
    toggle.libraryViewMode = ot::ui::LibraryViewMode::List;
    toggle.libraryHistory = grid.libraryHistory;
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::List);
    EXPECT(clickPageButton(toggle, L"List"));
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::Grid);
    EXPECT(handleShellTestInput(toggle,
        {ot::ui::ShellInputKind::Wheel, 700.0f, 380.0f, 0, ot::ui::ShellKey::Other, false, -120}));
    EXPECT(toggle.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset > 0.0f);
    EXPECT(clickPageButton(toggle, L"Grid"));
    EXPECT(toggle.libraryViewMode == ot::ui::LibraryViewMode::List);
    EXPECT_EQ(toggle.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Library)].targetOffset, 0.0f);
}

void testDownloadSettingsControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT_EQ(state.downloadMp3Kbps, 320);
    EXPECT(state.sponsorBlockEnabled);
    EXPECT(clickControlByTooltip(state, L"settings.download-quality"));
    EXPECT_EQ(state.downloadMp3Kbps, 256);
    EXPECT(state.requestDownloadSettingsChange);

    state.requestDownloadSettingsChange = false;
    EXPECT(clickControlByTooltip(state, L"settings.sponsorblock"));
    EXPECT(!state.sponsorBlockEnabled);
    EXPECT(state.requestDownloadSettingsChange);
}

void testDownloadsFolderSettingsControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.downloadsDirectory = L"C:\\Music\\OmniTune";
    EXPECT(clickControlByTooltip(state, L"settings.download-folder"));
    EXPECT(state.requestChooseDownloadsDirectory);
    EXPECT_EQ(state.downloadsDirectory, std::wstring(L"C:\\Music\\OmniTune"));
}

void testSettingsSearchCollapseAndFocusRestore() {
    ot::ui::frame::begin(80'000.0);
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;

    auto* header = findControlByTooltip<ot::ui::Widget>(state, L"settings.header");
    EXPECT(header != nullptr);
    EXPECT(header && header->preferredHeight(1000.0f) == 72.0f);
    EXPECT(header && header->preferredHeight(599.0f) == 116.0f);
    auto* search = findControlByTooltip<ot::ui::TextBox>(state, L"settings.search");
    EXPECT(search != nullptr);
    EXPECT(typeIntoControlByTooltip(state, L"settings.search", L"proxy"));
    EXPECT_EQ(state.settingsSearchQuery, std::wstring(L"proxy"));
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.card.3") != nullptr);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.card.0") == nullptr);

    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(state.settingsSearchQuery.empty());
    EXPECT(window->focusedWidget() != search);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.card.0") != nullptr);

    auto* proxyHeader = findControlByTooltip<ot::ui::Button>(state, L"settings.card.3");
    auto* proxyMode = findControlByTooltip<ot::ui::Button>(state, L"settings.proxy-mode");
    EXPECT(proxyHeader && proxyHeader->rect().height() == 64.0f);
    EXPECT(proxyMode && focusControlByTooltip(state, L"settings.proxy-mode"));
    if (proxyMode) {
        const auto modeRect = proxyMode->toWindow(proxyMode->rect());
        EXPECT(window->mouseDown({modeRect.cx(), modeRect.cy()}));
        EXPECT(window->hasPointerCapture());
        state.settingsExpandedCards &= ~(1u << 3);
        ot::ui::syncShellWindow(*window, state);
        EXPECT(!window->hasPointerCapture());
        EXPECT(!proxyMode->pressed());
        EXPECT(window->focusedWidget() == proxyHeader);
        EXPECT(!proxyMode->focusable);
        EXPECT(!proxyMode->hitTestVisible);
        ot::ui::frame::begin(80'250.0);
        ot::ui::syncShellWindow(*window, state);
        EXPECT(proxyMode->focusable);
        EXPECT(proxyMode->hitTestVisible);
        EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.proxy-mode") == nullptr);
    }

    EXPECT(activateControlByTooltip(state, L"settings.expand-all"));
    EXPECT_EQ(state.settingsExpandedCards, 0xFFFFFFFFu);
    EXPECT(activateControlByTooltip(state, L"settings.collapse-all"));
    EXPECT_EQ(state.settingsExpandedCards, 0u);
    ot::ui::frame::begin(80'500.0);
    ot::ui::syncShellWindow(*window, state);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.proxy-mode") == nullptr);
    ot::ui::frame::begin(80'750.0);

    state.settingsSearchQuery = L"theme";
    ot::ui::syncShellWindow(*window, state);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.card.3") == nullptr);
    EXPECT(ot::ui::scrollSettingsToCard(state, "proxy"));
    EXPECT(state.settingsSearchQuery.empty());
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.card.3") != nullptr);
}

void testThemeModeCycleControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT_EQ(state.themeMode, 0);
    EXPECT(clickControlByTooltip(state, L"settings.theme-mode"));
    EXPECT_EQ(state.themeMode, 1);
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(clickControlByTooltip(state, L"settings.theme-mode"));
    EXPECT_EQ(state.themeMode, 2);
    EXPECT(state.requestThemeChange);
}

void testSpotifyLoginSettingsControl() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(clickControlByTooltip(state, L"settings.spotify-login"));
    EXPECT(state.requestSpotifyLogin);

    state.requestSpotifyLogin = false;
    state.spotifyLoginBusy = true;
    EXPECT(!clickControlByTooltip(state, L"settings.spotify-login"));
    EXPECT(!state.requestSpotifyLogin);
    auto* login = findControlByTooltip<ot::ui::Button>(state, L"settings.spotify-login");
    EXPECT(login && !login->enabled());
    if (auto* window = ot::ui::shellUiWindow(state)) {
        ot::gfx::Renderer renderer;
        window->paint(renderer);
        EXPECT(login && !login->enabled());
    }
}

void testSettingsActionRowsFitNarrowLayout() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.windowWidth = 600;
    state.windowHeight = 900;
    auto* button = findControlByTooltip<ot::ui::Button>(state, L"settings.mini-player");
    EXPECT(button != nullptr);
    if (!button || !button->parent()) return;
    auto* title = dynamic_cast<ot::ui::Label*>(button->parent()->children()[0].get());
    auto* detail = dynamic_cast<ot::ui::Label*>(button->parent()->children()[1].get());
    EXPECT(title && detail);
    if (!title || !detail) return;
    EXPECT(button->rect().top >= detail->rect().bottom);
    EXPECT(button->parent()->rect().height() >= button->rect().bottom);
}

void testSpotifyAccountSwitchRequestsNextSavedAccount() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.activeSpotifyAccountId = "account-a";
    state.spotifyAccounts = {{"account-a", L"Account A"}, {"account-b", L"Account B"}};
    EXPECT(clickControlByTooltip(state, L"settings.spotify-switch"));
    EXPECT_EQ(state.requestSpotifySwitchAccountId, std::string("account-b"));
    EXPECT_EQ(state.activeSpotifyAccountId, std::string("account-a"));

    state.requestSpotifySwitchAccountId.clear();
    state.spotifySwitchBusy = true;
    EXPECT(!clickControlByTooltip(state, L"settings.spotify-switch"));
    EXPECT(state.requestSpotifySwitchAccountId.empty());
}

void testPlaybackOutputSettingsControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.audioOutputDevices.push_back({L"device-id", L"USB Headphones"});
    EXPECT_EQ(state.volumePercent, 70);

    EXPECT(clickControlByTooltip(state, L"settings.output-device"));
    EXPECT(state.outputDeviceMenuOpen);
    EXPECT(clickControlByTooltip(state, L"settings.output-device.0"));
    EXPECT_EQ(state.outputDeviceId, std::wstring(L"device-id"));
    EXPECT_EQ(state.outputDeviceName, std::wstring(L"USB Headphones"));
    EXPECT(state.requestAudioSettingsChange);

    state.requestAudioSettingsChange = false;
    EXPECT(focusControlByTooltip(state, L"settings.playback.volume"));
    for (int i = 0; i < 4; ++i)
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(state.volumePercent, 50);
    EXPECT(state.requestAudioSettingsChange);

    state.requestAudioSettingsChange = false;
    EXPECT(clickControlByTooltip(state, L"settings.exclusive-audio"));
    EXPECT(state.exclusiveAudio);
    EXPECT(state.requestAudioSettingsChange);
}

void testSettingsScrollReachesLastCard() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.settingsExpandedCards = 0x3FFu;

    auto* settingsPage = findPageControl<ot::ui::ScrollView>(state, [](const auto& view) {
        return view.rect().width() > 500.0f;
    });
    auto* lastControl = findControlByTooltip<ot::ui::Button>(state, L"settings.update-skip");
    EXPECT(settingsPage != nullptr);
    EXPECT(lastControl != nullptr);
    if (!settingsPage || !lastControl) return;

    const float maxOffset = settingsPage->maxScroll();
    EXPECT(maxOffset > 0.0f);
    settingsPage->scrollTo(0.0f, false);
    const auto viewportAtTop = settingsPage->toWindow(settingsPage->rect());
    ot::ui::ShellInput wheel{ot::ui::ShellInputKind::Wheel, viewportAtTop.right - 4.0f,
                             viewportAtTop.cy()};
    wheel.wheelDelta = -120;
    int wheelTicks = 0;
    while (settingsPage->scrollTarget() + 0.5f < maxOffset && wheelTicks < 64) {
        EXPECT(ot::ui::handleInput(state, wheel));
        ++wheelTicks;
    }
    EXPECT(wheelTicks > 0);
    EXPECT(wheelTicks < 64);
    EXPECT(settingsPage->scrollTarget() >= maxOffset - 0.5f);
    settingsPage->scrollTo(settingsPage->scrollTarget(), false);
    if (auto* window = ot::ui::shellUiWindow(state)) window->runLayout();

    const auto viewport = settingsPage->toWindow(settingsPage->rect());
    const auto control = lastControl->toWindow(lastControl->rect());
    EXPECT(control.top >= viewport.top - 1.0f);
    EXPECT(control.bottom <= viewport.bottom + 1.0f);
    EXPECT(settingsPage->scrollY() > 0.0f);
    EXPECT(settingsPage->scrollY() <= maxOffset + 1.0f);
}

void testProxySettingsEditorAndScrolling() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;

    auto* settingsPage = findPageControl<ot::ui::ScrollView>(state, [](const auto& view) { return view.rect().width() > 500.0f; });
    EXPECT(settingsPage != nullptr);
    EXPECT(findPageControl<ot::ui::Label>(state, [](const auto& label) {
        return label.text() == L"Proxy settings are saved.";
    }) == nullptr);
    const auto viewport = settingsPage ? settingsPage->toWindow(settingsPage->rect()) : ot::ui::Rect{};
    ot::ui::ShellInput wheel{ot::ui::ShellInputKind::Wheel, viewport.right - 4.0f, viewport.cy()};
    wheel.wheelDelta = -120;
    EXPECT(settingsPage && ot::ui::handleInput(state, wheel));
    if (settingsPage) settingsPage->scrollTo(240.0f, false);
    auto* settingsWindow = ot::ui::shellUiWindow(state);
    if (settingsWindow) ot::ui::syncShellWindow(*settingsWindow, state);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset > 0.0f);
    EXPECT(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].offset > 0.0f);

    EXPECT(ot::ui::scrollSettingsToCard(state, "proxy"));
    EXPECT(clickControlByTooltip(state, L"settings.proxy-mode"));
    EXPECT_EQ(state.proxyMode, std::string("off"));
    EXPECT(clickControlByTooltip(state, L"settings.proxy-mode"));
    EXPECT_EQ(state.proxyMode, std::string("http"));
    EXPECT(findPageControl<ot::ui::Label>(state, [](const auto& label) {
        return label.text() == L"Proxy settings are saved.";
    }) != nullptr);
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "connections"));

    // Host, numeric Port, Username, Password.
    EXPECT(typeIntoControlByTooltip(state, L"settings.proxy-host", L"proxy.example.com"));
    EXPECT(state.proxyHostFocused);
    EXPECT_EQ(state.proxyHost, std::wstring(L"proxy.example.com"));

    EXPECT(typeIntoControlByTooltip(state, L"settings.proxy-port", L"8"));
    EXPECT(state.proxyPortFocused);
    EXPECT(!state.proxyHostFocused);
    EXPECT(!handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, L'a', ot::ui::ShellKey::Other}));
    EXPECT(typeIntoControlByTooltip(state, L"settings.proxy-port", L"080"));
    EXPECT_EQ(state.proxyPort, std::wstring(L"8080"));

    EXPECT(typeIntoControlByTooltip(state, L"settings.proxy-user", L"alice"));
    EXPECT(state.proxyUserFocused);
    EXPECT_EQ(state.proxyUser, std::wstring(L"alice"));

    EXPECT(typeIntoControlByTooltip(state, L"settings.proxy-password", L"s3cr3t"));
    EXPECT(state.proxyPasswordFocused);
    EXPECT_EQ(state.proxyPassword, std::wstring(L"s3cr3t"));
    EXPECT(state.proxyInputsDirty);
    auto* password = findControlByTooltip<ot::ui::TextBox>(state, L"settings.proxy-password");
    EXPECT(password && password->config().masked);
    if (password) {
        const std::wstring secret = password->text();
        ot::ui::ShellInput copy{ot::ui::ShellInputKind::Key};
        copy.controlPressed = true;
        copy.virtualKey = 'C';
        EXPECT(handleShellTestInput(state, copy));
        EXPECT_EQ(password->text(), secret);
        copy.virtualKey = 'X';
        EXPECT(handleShellTestInput(state, copy));
        EXPECT_EQ(password->text(), secret);
    }

    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!state.proxyPasswordFocused);
    EXPECT(!state.proxyInputsDirty);
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.proxy-bypass-local"));
    EXPECT(state.proxyBypassLocal);
    EXPECT(state.requestProxySettingsChange);
    state.requestProxySettingsChange = false;

    state.proxyPasswordSaved = true;
    EXPECT(clickControlByTooltip(state, L"settings.proxy-clear-password"));
    EXPECT(state.requestClearProxyPassword);
    EXPECT(state.proxyPassword.empty());

    EXPECT(clickControlByTooltip(state, L"settings.proxy-test"));
    EXPECT(state.requestTestProxyConnection);

    // Switching to System hides the credential fields while retaining the rest of the card.
    EXPECT(clickControlByTooltip(state, L"settings.proxy-mode"));
    EXPECT_EQ(state.proxyMode, std::string("socks5"));
    EXPECT(clickControlByTooltip(state, L"settings.proxy-mode"));
    EXPECT_EQ(state.proxyMode, std::string("system"));
    EXPECT(findControlByTooltip<ot::ui::TextBox>(state, L"settings.proxy-password") == nullptr);
    EXPECT(findPageControl<ot::ui::Label>(state, [](const auto& label) {
        return label.text() == L"Proxy settings are saved.";
    }) == nullptr);

    // Keyboard focus activates these retained settings controls and fields.
    ot::ui::ShellState kb;
    kb.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::scrollSettingsToCard(kb, "filters"));
    EXPECT(focusControlByTooltip(kb, L"settings.ai-blocklist-refresh"));
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(kb.requestRefreshAiBlocklist);
    kb.requestRefreshAiBlocklist = false;
    EXPECT(ot::ui::scrollSettingsToCard(kb, "proxy"));
    EXPECT(focusControlByTooltip(kb, L"settings.proxy-mode"));
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(kb.proxyMode, std::string("off"));
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT_EQ(kb.proxyMode, std::string("socks5"));
    EXPECT(kb.requestProxySettingsChange);
    kb.requestProxySettingsChange = false;
    EXPECT(focusControlByTooltip(kb, L"settings.proxy-host"));
    EXPECT(kb.proxyHostFocused);
    EXPECT(kb.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset > 0.0f);
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Character, 0, 0, L'1', ot::ui::ShellKey::Other}));
    EXPECT_EQ(kb.proxyHost, std::wstring(L"1"));
    EXPECT(handleShellTestInput(kb, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(!kb.proxyHostFocused);
    EXPECT(kb.requestProxySettingsChange);

    EXPECT_EQ(ot::ui::parseProxyPort(L"").value_or(-1), 0);
    EXPECT_EQ(ot::ui::parseProxyPort(L" 7890 ").value_or(-1), 7890);
    EXPECT(!ot::ui::parseProxyPort(L"0").has_value());
    EXPECT(!ot::ui::parseProxyPort(L"65536").has_value());
    EXPECT(!ot::ui::parseProxyPort(L"12ab").has_value());
}

void testRemainingSettingsControlsAndStats() {
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(0), std::wstring(L"0.0 sec saved so far"));
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(12'500), std::wstring(L"12.5 sec saved so far"));
    EXPECT_EQ(ot::ui::formatSavedTimeLabel(150'000), std::wstring(L"2.5 min saved so far"));

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    state.lanAdapters = {{"192.168.1.42", L"Wi-Fi \u2014 192.168.1.42 (Wi-Fi)"},
                         {"10.0.0.5", L"Ethernet \u2014 10.0.0.5 (Ethernet)"}};
    state.podcastSavedTimeMs = 150'000;
    EXPECT(!ot::ui::scrollSettingsToCard(state, "does-not-exist"));

    EXPECT(ot::ui::scrollSettingsToCard(state, "podcasts"));
    EXPECT(clickControlByTooltip(state, L"settings.podcast-voice-boost"));
    EXPECT(state.podcastVoiceBoost);
    EXPECT(state.requestPodcastSettingsChange);
    state.requestPodcastSettingsChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.podcast-trim-silence"));
    EXPECT(state.podcastTrimSilence);
    EXPECT(state.requestPodcastSettingsChange);
    state.requestPodcastSettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "sync"));
    EXPECT(clickControlByTooltip(state, L"settings.sync-metered"));
    EXPECT(state.syncOnMetered);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.new-release-notifications"));
    EXPECT(state.newReleaseNotifications);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.genre-lookup"));
    EXPECT(!state.genreLookup);
    EXPECT(state.requestBehaviorSettingsChange);
    state.requestBehaviorSettingsChange = false;

    EXPECT(ot::ui::scrollSettingsToCard(state, "filters"));
    EXPECT(clickControlByTooltip(state, L"settings.remote-adapter"));
    EXPECT_EQ(state.remoteAddress, std::string("192.168.1.42"));
    EXPECT(state.requestRemoteSettingsChange);
    state.requestRemoteSettingsChange = false;
    EXPECT(clickControlByTooltip(state, L"settings.remote-adapter"));
    EXPECT_EQ(state.remoteAddress, std::string("10.0.0.5"));
    EXPECT(clickControlByTooltip(state, L"settings.remote-adapter"));
    EXPECT(state.remoteAddress.empty());

    // Disconnected saved remote IP resets cleanly back to Automatic on click.
    state.remoteAddress = "10.99.99.9";
    EXPECT(clickControlByTooltip(state, L"settings.remote-adapter"));
    EXPECT(state.remoteAddress.empty());

    // AI Artist filter segmented control & community blocklist Update now.
    EXPECT(clickControlByTooltip(state, L"settings.ai-filter"));
    EXPECT_EQ(state.aiFilter, std::string("mark"));
    EXPECT(state.requestAiFilterChange);
    state.requestAiFilterChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.ai-filter"));
    EXPECT_EQ(state.aiFilter, std::string("hide"));
    EXPECT(state.requestAiFilterChange);
    state.requestAiFilterChange = false;

    EXPECT(clickControlByTooltip(state, L"settings.ai-filter"));
    EXPECT_EQ(state.aiFilter, std::string("off"));
    EXPECT(state.requestAiFilterChange);

    EXPECT(clickControlByTooltip(state, L"settings.ai-blocklist-refresh"));
    EXPECT(state.requestRefreshAiBlocklist);
    state.requestRefreshAiBlocklist = false;
    state.aiBlocklistBusy = true;
    EXPECT(!clickControlByTooltip(state, L"settings.ai-blocklist-refresh"));
    EXPECT(!state.requestRefreshAiBlocklist);
}

void testMiniPlayerSettingsControlAndStripActions() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(clickControlByTooltip(state, L"settings.mini-player"));
    EXPECT(state.requestMiniPlayer);

    state.requestMiniPlayer = false;
    EXPECT(focusControlByTooltip(state, L"settings.mini-player"));
    EXPECT(retainedKeyboardFocus(state));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestMiniPlayer);

    EXPECT(ot::ui::miniPlayerActionAt(283.0f, 28.0f) == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(324.0f, 28.0f) == ot::ui::MiniPlayerAction::ToggleLike);
    EXPECT(ot::ui::miniPlayerActionAt(360.0f, 28.0f) == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(200.0f, 28.0f) == ot::ui::MiniPlayerAction::None);
    EXPECT(ot::ui::miniPlayerSize("strip").widthDip == 380);
    EXPECT(ot::ui::miniPlayerSize("square").widthDip == 288);
    EXPECT(ot::ui::miniPlayerSize("square").heightDip == 288);
    EXPECT(ot::ui::miniPlayerSize("wide").widthDip == 520);
    EXPECT(ot::ui::miniPlayerSize("wide").heightDip == 168);
    EXPECT(ot::ui::miniPlayerActionAt(144.0f, 250.0f, "square") == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(264.0f, 24.0f, "square") == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(430.0f, 50.0f, "wide") == ot::ui::MiniPlayerAction::TogglePlayback);
    EXPECT(ot::ui::miniPlayerActionAt(480.0f, 50.0f, "wide") == ot::ui::MiniPlayerAction::ToggleLike);
    EXPECT(ot::ui::miniPlayerActionAt(500.0f, 14.0f, "wide") == ot::ui::MiniPlayerAction::Close);
    EXPECT(ot::ui::miniPlayerActionAt(250.0f, 155.0f, "wide") == ot::ui::MiniPlayerAction::Seek);

    state.volumePercent = 70;
    state.requestAudioSettingsChange = false;
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, 120));
    EXPECT_EQ(state.volumePercent, 75);
    EXPECT(state.requestAudioSettingsChange);
    EXPECT(state.miniPlayerVolumeHudVisible);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, -240));
    EXPECT_EQ(state.volumePercent, 65);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, 2400));
    EXPECT_EQ(state.volumePercent, 100);
    EXPECT(ot::ui::adjustMiniPlayerVolume(state, -2400));
    EXPECT_EQ(state.volumePercent, 0);
    EXPECT(!ot::ui::adjustMiniPlayerVolume(state, 0));
}

void testMiniPlayerPlacementSnapsAndVisibility() {
    const ot::ui::MiniRect workArea{0, 0, 1920, 1080};
    const auto topLeft = ot::ui::snapMiniRect({11, 19, 391, 75}, workArea, 96);
    EXPECT_EQ(topLeft.left, 0);
    EXPECT_EQ(topLeft.top, 0);
    EXPECT_EQ(topLeft.right, 380);
    EXPECT_EQ(topLeft.bottom, 56);

    const auto bottomRight = ot::ui::snapMiniRect({1532, 1001, 1912, 1057}, workArea, 144);
    EXPECT_EQ(bottomRight.right, 1920);
    EXPECT_EQ(bottomRight.bottom, 1080);

    EXPECT(ot::ui::miniRectVisibleOnWorkArea({-300, 100, 80, 160}, workArea));
    EXPECT(!ot::ui::miniRectVisibleOnWorkArea({-370, 100, 10, 160}, workArea));

    nlohmann::json places = {{"square", nlohmann::json::array({120, 240})}};
    places = ot::ui::writeMiniPlayerPlace(places, "strip", -40, 80);
    const auto strip = ot::ui::readMiniPlayerPlace(places, "strip");
    const auto square = ot::ui::readMiniPlayerPlace(places, "square");
    EXPECT(strip.has_value());
    EXPECT(strip && strip->x == -40 && strip->y == 80);
    EXPECT(square && square->x == 120 && square->y == 240);
    EXPECT(!ot::ui::readMiniPlayerPlace(places, "wide").has_value());
    EXPECT(!ot::ui::readMiniPlayerPlace(nlohmann::json::array(), "strip").has_value());
}

void testEqualizerRouteAndControls() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("equalizer", &recognized) == ot::ui::Route::Equalizer);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::Equalizer) == "equalizer");

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(clickControlByTooltip(state, L"settings.open-equalizer"));
    EXPECT(state.route == ot::ui::Route::Equalizer);
    EXPECT(clickControlByTooltip(state, L"equalizer.enabled"));
    EXPECT(state.eqEnabled);
    EXPECT(state.requestEqSettingsChange);

    EXPECT(typeIntoControlByTooltip(state, L"equalizer.autoeq-search", L"HD"));
    EXPECT(state.autoEqSearchFocused);
    EXPECT(state.requestAutoEqSearch);
    state.requestAutoEqSearch = false;
    state.autoEqResults = {{"oratory/HD600", L"Sennheiser HD 600", L"oratory1990"},
                           {"crinacle/HD600", L"Sennheiser HD 600", L"crinacle"}};
    state.autoEqSearching = false;
    state.autoEqStatus.clear();
    state.autoEqSuggestionsOpen = true;
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(activateControlByTooltip(state, L"equalizer.autoeq-result.0"));
    EXPECT_EQ(state.requestAutoEqProfilePath, std::string("oratory/HD600"));
    EXPECT(state.autoEqProfileLoading);
    state.requestAutoEqProfilePath.clear();
    state.autoEqProfileLoading = false;
    state.autoEqResults[0] = {"alternate/HD600", L"Updated Sennheiser HD 600", L"alternate source"};
    if (window) ot::ui::syncShellWindow(*window, state);
    auto* resultButton = findControlByTooltip<ot::ui::Button>(state, L"equalizer.autoeq-result.0");
    auto* resultLabel = resultButton && resultButton->parent() && !resultButton->parent()->children().empty()
        ? dynamic_cast<ot::ui::Label*>(resultButton->parent()->children()[0].get()) : nullptr;
    EXPECT(resultLabel && resultLabel->text() == L"Updated Sennheiser HD 600");
    EXPECT(activateControlByTooltip(state, L"equalizer.autoeq-result.0"));
    EXPECT_EQ(state.requestAutoEqProfilePath, std::string("alternate/HD600"));
    state.requestAutoEqProfilePath.clear();

    state.requestEqSettingsChange = false;
    auto* band = findControlByTooltip<ot::ui::Widget>(state, L"equalizer.band.0");
    EXPECT(band != nullptr);
    EXPECT(focusControlByTooltip(state, L"equalizer.band.0"));
    snapRetainedWidgetIntoView(band);
    EXPECT(handleShellTestInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.eqGainsDb[0], 0.5f);
    EXPECT(state.requestEqSettingsChange);
    if (band) {
        const auto rect = band->toWindow(band->rect());
        ot::ui::ShellInput wheel{ot::ui::ShellInputKind::Wheel, rect.cx(), rect.cy()};
        wheel.wheelDelta = 120;
        EXPECT(window && window->hitTest({rect.cx(), rect.cy()}) == band);
        EXPECT(ot::ui::handleInput(state, wheel));
        EXPECT_EQ(state.eqGainsDb[0], 1.0f);
        const float dragStart = state.eqGainsDb[0];
        EXPECT(window && window->mouseDown({rect.cx(), rect.top + 20.0f}));
        EXPECT(window && window->hasPointerCapture());
        if (window) window->mouseMove({rect.cx(), rect.bottom - 20.0f});
        EXPECT(state.eqGainsDb[0] != dragStart);
        if (window) window->cancelPointerCapture();
        EXPECT(window && !window->hasPointerCapture());
        EXPECT_EQ(state.eqGainsDb[0], dragStart);
    }

    state.eqPreset = "custom";
    state.eqGainsDb[0] = 6.0f;
    state.eqPreampDb = -3.0f;
    state.requestEqSettingsChange = false;
    EXPECT(clickControlByTooltip(state, L"equalizer.preset"));
    EXPECT(state.eqPresetMenuOpen);
    EXPECT(clickControlByTooltip(state, L"equalizer.preset.0"));
    EXPECT_EQ(state.eqPreset, std::string("flat"));
    EXPECT_EQ(state.eqGainsDb[0], 0.0f);
    EXPECT(state.requestEqSettingsChange);
    EXPECT(clickControlByTooltip(state, L"equalizer.preset"));
    EXPECT(clickControlByTooltip(state, L"equalizer.preset.1"));
    EXPECT_EQ(state.eqPreset, std::string("bass"));
    EXPECT_EQ(state.eqGainsDb[0], 6.0f);

    state.eqPreampDb = -3.0f;
    EXPECT(clickControlByTooltip(state, L"equalizer.reset"));
    EXPECT_EQ(state.eqPreset, std::string("flat"));
    EXPECT_EQ(state.eqPreampDb, 0.0f);
    EXPECT(std::all_of(state.eqGainsDb.begin(), state.eqGainsDb.end(), [](float gain) { return gain == 0.0f; }));
    EXPECT(clickControlByTooltip(state, L"equalizer.autoeq-import"));
    EXPECT(state.requestImportAutoEqProfile);
    state.autoEqActiveProfile = L"Sennheiser HD 600";
    state.autoEqActiveProfilePath = "oratory/HD600";
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"equalizer.autoeq-source") != nullptr);
    EXPECT(activateControlByTooltip(state, L"equalizer.autoeq-source"));
    EXPECT(state.requestOpenAutoEqProfilePage);
    state.requestOpenAutoEqProfilePage = false;
    state.autoEqActiveProfilePath.clear();
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"equalizer.autoeq-source") == nullptr);
    state.autoEqActiveProfilePath = "oratory/HD600";
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(clickControlByTooltip(state, L"equalizer.autoeq-clear"));
    EXPECT(state.requestClearAutoEqProfile);
    EXPECT(clickControlByTooltip(state, L"equalizer.back-to-settings"));
    EXPECT(state.route == ot::ui::Route::Settings);
}

void testThemeStudioPresetsAndAccentPicker() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("theme-studio", &recognized) == ot::ui::Route::ThemeStudio);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::ThemeStudio) == "theme-studio");

    ot::ui::ShellState keyboardRoute;
    keyboardRoute.moreNavExpanded = true;
    for (int i = 0; i < 15; ++i)
        EXPECT(handleShellTestInput(keyboardRoute,
            {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Tab}));
    EXPECT_EQ(retainedFocusIndex(keyboardRoute), 14);
    EXPECT(handleShellTestInput(keyboardRoute,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(keyboardRoute.route == ot::ui::Route::ThemeStudio);

    ot::ui::ShellState state;
    state.route = ot::ui::Route::Settings;
    EXPECT(clickControlByTooltip(state, L"settings.open-theme-studio"));
    EXPECT(state.route == ot::ui::Route::ThemeStudio);
    EXPECT(activateControlByTooltip(state, L"theme-studio.preset.4"));
    EXPECT_EQ(state.themeDark, std::string("nord"));
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    EXPECT(activateControlByTooltip(state, L"theme-studio.font.1"));
    EXPECT_EQ(state.uiFont, std::wstring(L"JetBrains Mono"));
    EXPECT(state.requestThemeChange);
    state.requestThemeChange = false;
    EXPECT(clickControlByTooltip(state, L"theme-studio.grain"));
    EXPECT(!state.grainEnabled);
    EXPECT(state.requestThemeChange);
    state.requestThemeChange = false;
    EXPECT(clickControlByTooltip(state, L"theme-studio.reduce-motion"));
    EXPECT(state.reduceMotion);
    EXPECT(state.requestThemeChange);

    state.requestThemeChange = false;
    auto* picker = findControlByTooltip<ot::ui::Widget>(state, L"theme-studio.accent-picker");
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(picker && window);
    EXPECT(focusControlByTooltip(state, L"theme-studio.accent-picker"));
    const std::string beforeArrow = state.fixedAccent;
    EXPECT(handleShellTestInput(state,
        {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT(state.fixedAccent != beforeArrow);
    EXPECT(state.requestThemeChange);
    EXPECT(ot::gfx::Theme::contrastRatio(state.theme.accent, state.theme.onAccent) >= 4.5);

    const auto pickerRect = picker ? picker->toWindow(picker->rect()) : ot::gfx::Rect{};
    const ot::ui::Point hueTop{pickerRect.right - 20.0f, pickerRect.top + pickerRect.height() * 0.20f};
    const ot::ui::Point hueBottom{pickerRect.right - 20.0f, pickerRect.top + pickerRect.height() * 0.76f};
    state.requestThemeChange = false;
    EXPECT(picker && retainedPointer(state, hueTop, ot::ui::ShellInputKind::PointerDown));
    EXPECT(state.themeStudioHueDragging);
    EXPECT(state.requestThemeChange);
    const std::string hueStart = state.fixedAccent;
    EXPECT(retainedPointer(state, hueBottom, ot::ui::ShellInputKind::PointerMove));
    EXPECT(state.fixedAccent != hueStart);
    EXPECT(retainedPointer(state, hueBottom, ot::ui::ShellInputKind::PointerUp));
    EXPECT(!state.themeStudioHueDragging);
    EXPECT(window && !window->hasPointerCapture());
    EXPECT_EQ(state.accentMode, 1);
    EXPECT_EQ(state.fixedAccent.size(), static_cast<size_t>(7));
    EXPECT(ot::gfx::Theme::contrastRatio(state.theme.accent, state.theme.onAccent) >= 4.5);

    const std::string beforeCancel = state.fixedAccent;
    const ot::ui::Point cancelPoint{pickerRect.right - 20.0f, pickerRect.top + pickerRect.height() * 0.42f};
    EXPECT(retainedPointer(state, cancelPoint, ot::ui::ShellInputKind::PointerDown));
    EXPECT(window && window->hasPointerCapture());
    if (window) window->cancelPointerCapture();
    EXPECT(window && !window->hasPointerCapture());
    EXPECT_EQ(state.fixedAccent, beforeCancel);
    EXPECT(!state.themeStudioHueDragging);

    const std::string beforeSvCancel = state.fixedAccent;
    const ot::ui::Point svPoint{pickerRect.left + 70.0f, pickerRect.top + 50.0f};
    EXPECT(retainedPointer(state, svPoint, ot::ui::ShellInputKind::PointerDown));
    EXPECT(state.themeStudioSvDragging);
    const std::string svDragStart = state.fixedAccent;
    EXPECT(retainedPointer(state, {svPoint.x + 30.0f, svPoint.y + 35.0f}, ot::ui::ShellInputKind::PointerMove));
    EXPECT(state.fixedAccent != svDragStart);
    if (window) window->cancelPointerCapture();
    EXPECT_EQ(state.fixedAccent, beforeSvCancel);
    EXPECT(!state.themeStudioSvDragging);
}

void testSyncStudioRouteAndEditingFlow() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("sync-studio", &recognized) == ot::ui::Route::SyncStudio);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::SyncStudio) == "sync-studio");

    ot::ui::ShellState state;
    state.route = ot::ui::Route::SyncStudio;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    state.currentTrackPath = "C:\\Music\\sync-test.mp3";
    state.playbackPositionMs = 2'350;
    EXPECT(typeIntoControlByTooltip(state, L"sync-studio.lyric-text", L"First line"));
    EXPECT(state.lyricsTextFocused);
    EXPECT(clickControlByTooltip(state, L"sync-studio.add-line"));
    EXPECT_EQ(state.lyricsEditor.lines().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(state.lyricsEditor.lines()[0].text, std::wstring(L"First line"));
    EXPECT(state.lyricsDirty);

    EXPECT(clickControlByTooltip(state, L"sync-studio.timestamp-action"));
    EXPECT_EQ(state.lyricsEditor.lines()[0].timestampMs.value_or(-1), static_cast<int64_t>(2'350));
    EXPECT(clickControlByTooltip(state, L"sync-studio.undo"));
    EXPECT(!state.lyricsEditor.lines()[0].timestampMs.has_value());
    EXPECT(state.lyricsDirty);

    EXPECT(replaceTextControlByTooltip(state, L"sync-studio.lyric-text", L"Edited line"));
    EXPECT(clickControlByTooltip(state, L"sync-studio.apply-text"));
    EXPECT_EQ(state.lyricsEditor.lines()[0].text, std::wstring(L"Edited line"));
    EXPECT(!state.lyricsEditor.lines()[0].timestampMs.has_value());
    EXPECT(replaceTextControlByTooltip(state, L"sync-studio.lyric-text", L"Second line"));
    EXPECT(clickControlByTooltip(state, L"sync-studio.add-line"));
    EXPECT_EQ(state.lyricsEditor.lines().size(), static_cast<std::size_t>(2));
    EXPECT_EQ(state.lyricsEditor.lines()[1].text, std::wstring(L"Second line"));

    EXPECT(clickControlByTooltip(state, L"sync-studio.align-clipboard"));
    EXPECT(state.requestSyncAlignClipboard);
    EXPECT(clickControlByTooltip(state, L"sync-studio.fetch-online"));
    EXPECT(state.requestSyncImportOnline);

    EXPECT(state.lyricsEditor.load({{1'000, L"One"}, {std::nullopt, L"Two"}, {5'000, L"Three"}}));
    state.lyricsDirty = false;
    state.lyricsSelectedLine = 0;
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(activateControlByTooltip(state, L"sync-studio.step.1"));
    EXPECT(state.lyricsEditor.step() == ot::lyrics::SyncStep::Interpolate);
    auto* list = findControlByTooltip<ot::ui::Widget>(state, L"sync-studio.lyric-lines");
    EXPECT(list != nullptr);
    if (list) {
        const auto r = list->rect();
        EXPECT(clickRetainedRect(state, list, {r.left, r.top + 6.0f, r.right, r.top + 42.0f}, false, true));
        EXPECT(clickRetainedRect(state, list, {r.left, r.top + 118.0f, r.right, r.top + 154.0f}, false, true));
    }
    EXPECT(state.lyricsHasFirstAnchor && state.lyricsHasSecondAnchor);
    EXPECT(clickControlByTooltip(state, L"sync-studio.timestamp-action"));
    EXPECT_EQ(state.lyricsEditor.lines()[1].timestampMs.value_or(-1), static_cast<int64_t>(3'000));
    EXPECT(state.lyricsDirty);
    EXPECT(clickControlByTooltip(state, L"sync-studio.undo"));
    EXPECT(!state.lyricsEditor.lines()[1].timestampMs.has_value());

    EXPECT(activateControlByTooltip(state, L"sync-studio.step.2"));
    EXPECT(state.lyricsEditor.step() == ot::lyrics::SyncStep::Preview);
    state.requestSeekMs = -1;
    list = findControlByTooltip<ot::ui::Widget>(state, L"sync-studio.lyric-lines");
    if (list) {
        const auto r = list->rect();
        EXPECT(clickRetainedRect(state, list, {r.left, r.top + 6.0f, r.right, r.top + 42.0f}));
    }
    EXPECT_EQ(state.requestSeekMs, int64_t{1'000});
    EXPECT(clickControlByTooltip(state, L"sync-studio.save"));
    EXPECT(state.requestLyricsSave);

    ot::ui::ShellState noLocalTrack;
    noLocalTrack.route = ot::ui::Route::SyncStudio;
    EXPECT(!clickControlByTooltip(noLocalTrack, L"sync-studio.save"));
    EXPECT(!noLocalTrack.requestLyricsSave);
}

void testShiftEnterQueuesFirstSearchResult() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.searchFocused = true;
    state.searchResults.push_back({"dQw4w9WgXcQ", L"Song title", L"Test artist", L"3:45", 225'000});
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter, true}));
    EXPECT_EQ(state.requestQueueVideoId, std::string("dQw4w9WgXcQ"));
    EXPECT(state.searchFocused);
    EXPECT(retainedTextInputFocused(state));
}

void testDownloadsQueueControls() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("downloads", &recognized) == ot::ui::Route::Downloads);
    EXPECT(recognized);
    EXPECT(ot::ui::routeName(ot::ui::Route::Downloads) == "downloads");

    ot::ui::ShellState state;
    state.moreNavExpanded = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 110.0f, 187.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 219.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Downloads);
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 300.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.youtubeUrlFocused);
    for (wchar_t ch : std::wstring_view(L"https://youtu.be/dQw4w9WgXcQ"))
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Character, 0, 0, ch, ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(state.requestYouTubeDownload);
    EXPECT(state.youtubeUrl == L"https://youtu.be/dQw4w9WgXcQ");

    state.requestYouTubeDownload = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 950.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestYouTubeDownload);

    state.requestYouTubeDownload = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1150.0f, 195.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestAddDownload);

    state.requestAddDownload = false;
    state.downloads.push_back({42, L"Local track", L"Running", L"", 0.5f, true});
    EXPECT(activateNamedButton(state, L"Cancel"));
    EXPECT_EQ(state.cancelDownloadId, static_cast<uint64_t>(42));
}

void testCompletedDownloadStartsPlayback() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Downloads;
    state.downloads.push_back({42, L"Local track", L"Completed", L"Saved: Local track.mp3", 1.0f, false, true,
                               L"C:\\Music\\Local track.mp3", L"Test artist", 180'000});
    EXPECT(activateNamedButton(state, L"Play"));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\Local track.mp3"));
    EXPECT_EQ(state.requestPlaybackTitle, std::wstring(L"Local track"));
    EXPECT_EQ(state.requestPlaybackArtist, std::wstring(L"Test artist"));
    EXPECT_EQ(state.requestPlaybackDurationMs, static_cast<int64_t>(180'000));
}

void testNowPlayingAndPlayerBarControls() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    const auto layout = nowLayout(state);
    EXPECT(clickNow(state, layout.transport[2]));
    EXPECT(state.requestTogglePlayback);
    EXPECT(clickNow(state, layout.transport[5]));
    EXPECT(state.requestStopPlayback);
    EXPECT(clickNow(state, layout.tools[0]));
    EXPECT(state.requestToggleLike && !state.requestLikeFromPlayerBar);
    EXPECT(clickNow(state, layout.seek));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(90'000));
    EXPECT(state.seekFocused && !state.seekFocusedInPlayerBar);
    state.route = ot::ui::Route::Home;
    state.seekFocused = false;
    state.requestTogglePlayback = false;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 540.0f, 745.0f}));
    EXPECT(state.requestTogglePlayback);
    state.requestSeekMs = -1;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 540.0f, 783.0f}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(90'000));
    EXPECT(state.seekFocused && state.seekFocusedInPlayerBar);
}

void testLikeShortcutAndSixTickHeartPop() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.playbackActive = true;
    ot::ui::ShellInput likeKey;
    likeKey.kind = ot::ui::ShellInputKind::Key;
    likeKey.key = ot::ui::ShellKey::Like;
    likeKey.controlPressed = true;
    EXPECT(handleShellTestInput(state, likeKey));
    EXPECT(state.requestToggleLike);
    EXPECT(state.requestLikeFromPlayerBar);

    state.requestToggleLike = false;
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 314.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestToggleLike);
    EXPECT(state.requestLikeFromPlayerBar);

    ot::ui::motion::setSystemAnimations(true);
    ot::ui::motion::setReduced(false);
    ot::ui::frame::begin(50'000.0);
    ot::ui::HeartPop pop;
    pop.start(true);
    EXPECT(pop.running());
    ot::ui::frame::begin(50'090.0);
    EXPECT(pop.pose(true).scale > 1.0f);
    ot::ui::frame::begin(50'300.0);
    EXPECT(!pop.running());
    ot::ui::motion::setReduced(true);
    pop.start(true);
    EXPECT(!pop.running());
    ot::ui::motion::setReduced(false);
}

void testWaveSeekBarHoverAndKeyboard() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    state.playbackChapters = {{0, L"Intro"}, {60'000, L"Verse"}, {120'000, L"Outro"}};

    EXPECT(handleShellTestInput(state, atRect(ot::ui::ShellInputKind::PointerMove, nowLayout(state).seek)));
    EXPECT(state.seekHoverActive);
    EXPECT(!state.seekHoverInPlayerBar);
    EXPECT_EQ(state.seekPreviewMs, static_cast<int64_t>(90'000));
    EXPECT_EQ(state.seekHoverChapter, std::wstring(L"Verse"));


    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerLeave, 0, 0, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.seekHoverActive);

    EXPECT(clickNow(state, nowLayout(state).seek));
    EXPECT(state.seekFocused);
    EXPECT(!state.seekFocusedInPlayerBar);
    state.playbackPositionMs = 30'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Left}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(25'000));
    state.playbackPositionMs = 25'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(30'000));
    state.playbackPositionMs = 60'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::PageUp}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(30'000));
    state.playbackPositionMs = 120'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::PageDown}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(150'000));
    state.playbackPositionMs = 5'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Home}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(0));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::End}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(180'000));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.seekFocused);

    state.route = ot::ui::Route::Home;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 660.0f, 783.0f}));
    EXPECT(state.seekFocused);
    EXPECT(state.seekFocusedInPlayerBar);
    state.playbackPositionMs = 178'000;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT_EQ(state.requestSeekMs, static_cast<int64_t>(180'000));
}

void testToastUsesRetainedHostAndIdles() {
    ot::ui::Window idle;
    EXPECT(!idle.hasPaintableOverlays());
    EXPECT_EQ(idle.invalidateAfterCalls(), 0);

    ot::ui::ShellState state;
    ot::ui::Window host;
    ot::ui::setRetainedToastHost(&host);
    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"", 0);
    EXPECT_EQ(host.overlayCount(), 0);
    EXPECT(!host.hasPaintableOverlays());

    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"First", 0, 1'000);
    ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Second", 100, 1'300);
    ot::ui::pushToast(state, ot::ui::ToastKind::Info, L"Third", 200, 1'800);
    EXPECT_EQ(host.overlayCount(), 1);
    EXPECT(!host.hasModal());
    EXPECT(host.hasPaintableOverlays());
    EXPECT_EQ(ot::ui::Toasts::hostOf(&host)->count(), 3);
    ot::ui::setRetainedToastHost(nullptr);
}

void testSearchShimmerPhaseLoops() {
    EXPECT_EQ(ot::ui::skeleton::kFrameMs, 33.0);
    ot::ui::frame::begin(0.0);
    EXPECT_EQ(ot::ui::frame::now(), 0.0);
    ot::ui::frame::begin(750.0);
    EXPECT_EQ(ot::ui::frame::now(), 750.0);
}

void testHomeSupportCardAndShelves() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Home;
    state.nowUnixSeconds = 1'000'000;
    EXPECT(ot::ui::isSupportCardVisible(state));
    state.supportCardHiddenAt = state.nowUnixSeconds;
    EXPECT(!ot::ui::isSupportCardVisible(state));
    state.nowUnixSeconds += 59LL * 86'400LL;
    EXPECT(!ot::ui::isSupportCardVisible(state));
    state.nowUnixSeconds += 86'400LL;
    EXPECT(ot::ui::isSupportCardVisible(state));

    // Verify live catalog shelves appear first above the fold and preserve cloud non-local invariant.
    state.supportCardHiddenAt = state.nowUnixSeconds;
    ot::ui::HomeShelfCard cloudCard;
    cloudCard.id = "vid-shelf";
    cloudCard.browseId = "MPREb_test";
    cloudCard.kind = "album";
    cloudCard.title = L"Cloud Shelf Album";
    EXPECT(!cloudCard.isLocal());
    state.homeShelves.push_back({L"Quick Picks", {cloudCard}});
    EXPECT(clickShelf(state, 0));
    EXPECT(state.requestPlaybackPath.empty());
    EXPECT_EQ(state.requestOpenShelfCardBrowseId, std::string("MPREb_test"));
}

void testSearchCategoryPillsAiFilterAndPagination() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Search;
    state.query = L"daft punk";

    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 534.0f, 148.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::YouTubeAlbums);
    EXPECT(state.requestSearchRefresh);
    state.requestSearchRefresh = false;

    ot::ui::SearchResultRowState albumRow;
    albumRow.kind = "album";
    albumRow.browseId = "MPREb_123";
    albumRow.title = L"Discovery";
    albumRow.artist = L"Daft Punk";
    albumRow.isAiMarked = false;
    EXPECT(!albumRow.isLocal());

    ot::ui::SearchResultRowState aiRow;
    aiRow.videoId = "aiVid1";
    aiRow.kind = "song";
    aiRow.title = L"Synthetic Track";
    aiRow.artist = L"AI Bot";
    aiRow.isAiMarked = true;
    state.searchResults = {albumRow, aiRow};
    state.searchHasMore = true;

    state.aiFilter = "mark";
    EXPECT_EQ(ot::ui::visibleSearchIndices(state).size(), static_cast<std::size_t>(2));
    state.aiFilter = "hide";
    const auto filtered = ot::ui::visibleSearchIndices(state);
    EXPECT_EQ(filtered.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(filtered[0], static_cast<std::size_t>(0));

    // Clicking "Open" button on row 0 dispatches browseId rather than local playback.
    EXPECT(clickShelf(state, 0, 0, true));
    EXPECT_EQ(state.requestOpenSearchBrowseId, std::string("MPREb_123"));

    // Row 1 (now Load more row when AI filter hides row 1).
    EXPECT(clickPageButton(state, L"Load more"));
    EXPECT(state.requestSearchMore);
}

void testRichTrackTableColumnsSortBpmMultiSelectAndSnooze() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::LikedSongs;

    ot::ui::LikedTrackRowState t1{"id-1", L"Zulu", L"Artist A", L"Album Z", L"C:\\Music\\z.mp3", 180'000};
    t1.bpm = 75.0;
    t1.camelotKey = L"8A";
    t1.musicalKey = L"Am";
    ot::ui::LikedTrackRowState t2{"id-2", L"Alpha", L"Artist B", L"Album A", L"C:\\Music\\a.mp3", 210'000};
    t2.bpm = 135.0;
    t2.camelotKey = L"5B";
    t2.musicalKey = L"C";
    ot::ui::LikedTrackRowState t3{"id-3", L"Cloud Only", L"Artist C", L"Album C", L"", 200'000};
    t3.bpm = 162.0;
    EXPECT(!t3.isLocal());
    state.likedTracks = {t1, t2, t3};

    EXPECT(activateMenuChoice(state, L"Filters", 0));
    EXPECT(state.requestTrackColumnsChange);
    EXPECT_EQ(state.trackColumnsMask, 1u | 16u | 32u);

    // Key notation cycles camelot to musical.
    state.requestTrackColumnsChange = false;
    EXPECT(activateMenuChoice(state, L"Filters", 2));
    EXPECT(state.requestTrackColumnsChange);
    EXPECT_EQ(state.keyNotation, std::string("musical"));

    EXPECT(activateMenuChoice(state, L"Filters", 1));
    EXPECT(state.bpmPresetFilter == ot::ui::BpmPresetFilter::Calm);
    EXPECT_EQ(ot::ui::visibleLikedTrackIndices(state).size(), static_cast<std::size_t>(1));
    EXPECT_EQ(ot::ui::visibleLikedTrackIndices(state)[0], static_cast<std::size_t>(0));
    state.bpmPresetFilter = ot::ui::BpmPresetFilter::All;

    // Sort by TITLE ascending through the live table header.
    EXPECT(clickTrackTableHeader(state, 12.0f));
    EXPECT(state.trackSortColumn == ot::ui::TrackSortColumn::Title);
    const auto sortedAsc = ot::ui::visibleLikedTrackIndices(state);
    EXPECT_EQ(state.likedTracks[sortedAsc[0]].title, std::wstring(L"Alpha"));

    // Ctrl+Click selects row 0 (id-2 "Alpha"), Shift+Click row 2 selects all 3.
    EXPECT(clickTrackTableRow(state, 0, true, false));
    EXPECT_EQ(state.selectedTrackIds.size(), static_cast<std::size_t>(1));
    EXPECT(state.requestPlaybackPath.empty());
    EXPECT(clickTrackTableRow(state, 2, false, true));
    EXPECT_EQ(state.selectedTrackIds.size(), static_cast<std::size_t>(3));

    EXPECT(clickPageButton(state, L"Play Next"));
    EXPECT(state.requestBatchPlayNext);
    state.requestBatchPlayNext = false;
    EXPECT(clickPageButton(state, L"Queue"));
    EXPECT(state.requestBatchQueue);
    state.requestBatchQueue = false;
    EXPECT(clickPageButton(state, L"Snooze"));
    EXPECT(state.requestBatchSnooze);
    EXPECT(ot::ui::isTrackSnoozed(state, "id-1"));
    EXPECT(ot::ui::isTrackSnoozed(state, "id-2"));
    state.requestBatchSnooze = false;
    EXPECT(clickPageButton(state, L"Unsnooze"));
    EXPECT(state.requestBatchUnsnooze);
    EXPECT(!ot::ui::isTrackSnoozed(state, "id-1"));
    EXPECT(!ot::ui::isTrackSnoozed(state, "id-2"));
}

void testLibraryTabsAndUnifiedTrackPlayback() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Library;
    state.likedTracks.push_back({"local:1", L"Local Song", L"Artist One", L"Album One", L"C:\\Music\\one.mp3", 180'000});
    state.likedTracks.push_back({"cloud:1", L"Cloud Song", L"Artist Two", L"Album Two", L"", 200'000});

    EXPECT(clickPageButton(state, L"Tracks"));
    EXPECT(state.libraryTab == ot::ui::LibraryTab::Tracks);

    EXPECT(clickLibraryCell(state, 0, true));
    EXPECT_EQ(state.requestPlaybackPath, std::wstring(L"C:\\Music\\one.mp3"));

    EXPECT(clickPageButton(state, L"Albums"));
    EXPECT(state.libraryTab == ot::ui::LibraryTab::Albums);
}

void testQueueDrawerMultiQueueSmartOrderAndProvenance() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.queueNames = {"Queue 1", "Queue 2"};
    state.activeQueueIndex = 0;

    ot::ui::QueueDrawerRowState localRow;
    localRow.id = "local:1";
    localRow.title = L"Local Jam";
    localRow.artist = L"Artist A";
    localRow.localPath = L"C:\\Music\\jam.mp3";
    localRow.current = true;
    ot::ui::QueueDrawerRowState cloudRow;
    cloudRow.id = "yt:abc";
    cloudRow.videoId = "abc";
    cloudRow.title = L"Cloud Track";
    cloudRow.artist = L"Artist B";
    EXPECT(localRow.isLocal());
    EXPECT(!cloudRow.isLocal());
    state.queueRows = {localRow, cloudRow};

    EXPECT(clickNow(state, nowLayout(state).tools[1]));
    EXPECT(state.queueDrawerOpen);

    const ot::ui::QueuePanelLayout panel(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight), true);
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, panel.panel.left + 110, panel.panel.top + 65, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestSwitchQueueIndex, 1);

    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, panel.panel.left + 60, panel.panel.top + 100, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestSmartOrderQueue);

    // Escape closes Queue drawer
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!state.queueDrawerOpen);
}

void testVideoSettingsAndNowPlayingControls() {
    ot::ui::ShellState state;
    state.windowWidth = 1120;
    state.windowHeight = 760;
    state.route = ot::ui::Route::NowPlaying;
    state.playbackActive = true;
    state.nowPlayingTitle = L"Song";

    const auto layout = nowLayout(state);
    EXPECT(clickNow(state, layout.actions[6]));
    EXPECT(state.requestToggleVideoMode);
    EXPECT(clickNow(state, layout.actions[7]));
    EXPECT(state.requestToggleVideoWindow);
    EXPECT(clickNow(state, layout.actions[8]));
    EXPECT(state.requestOpenVideoPicker);

    ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::VideoPicker);
    state.videoPickerChoices.push_back({"vid12345678", L"Official MV", L"Vevo", L"3:42", true});
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::VideoPicker));

    // Activate the retained Video controls from the keyboard after scrolling to that settings section.
    state.playbackActive = false;
    state.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::scrollSettingsToCard(state, "video"));
    EXPECT(activateControlByTooltip(state, L"settings.video-remember"));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT(state.rememberVideoMode);

    state.requestVideoSettingsChange = false;
    EXPECT(activateControlByTooltip(state, L"settings.video-official"));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT(!state.videoOfficial);

    state.requestVideoSettingsChange = false;
    EXPECT(activateControlByTooltip(state, L"settings.video-quality"));
    EXPECT(state.requestVideoSettingsChange);
    EXPECT_EQ(state.videoQuality, 1080);
}

void testLyricsSettingsOverlayPickerSearchAndSyncPreview() {
    // 1. Settings -> Lyrics controls (sources cycle, download embed, romanize, enable)
    ot::ui::ShellState settings;
    settings.route = ot::ui::Route::Settings;
    EXPECT(ot::ui::scrollSettingsToCard(settings, "lyrics-settings"));
    EXPECT(activateControlByTooltip(settings, L"settings.lyrics-enabled"));
    EXPECT(settings.requestLyricsSettingsChange);
    EXPECT(activateControlByTooltip(settings, L"settings.lyrics-source.0"));
    EXPECT(settings.lyricsSources.find("-betterlyrics") == 0);
    EXPECT(activateControlByTooltip(settings, L"settings.lyrics-sources-reset"));
    EXPECT(settings.lyricsSources == "betterlyrics,apple,lrclib,spotify,kugou,-netease");

    // 2. Search -> Lyrics filter pill & snippet click-through
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"neon skyline";
    EXPECT(clickSearchAdvancedOption(search, 2));
    EXPECT(search.searchFilter == ot::ui::SearchFilterMode::Lyrics);
    EXPECT(search.requestSearchRefresh);
    ot::ui::SearchResultRowState lrcRow;
    lrcRow.kind = "lyrics";
    lrcRow.snippetSource = "genius";
    lrcRow.title = L"Neon Skyline";
    lrcRow.artist = L"Synth Artist";
    lrcRow.album = L"Neon skyline glowing";
    lrcRow.subtitleHighlights = {{0, 12}};
    search.searchResults = {lrcRow};
    search.requestSearchRefresh = false;
    EXPECT(activateSearchTrack(search));
    EXPECT(search.searchFilter == ot::ui::SearchFilterMode::YouTubeAll);
    EXPECT_EQ(search.query, std::wstring(L"Neon Skyline Synth Artist"));
    EXPECT(search.requestSearchRefresh);

    // 3. Ctrl+Shift+L fullscreen lyrics, [ / ] offsets, seek click, and Escape close
    ot::ui::ShellState fs;
    fs.windowWidth = 1280;
    fs.windowHeight = 760;
    fs.route = ot::ui::Route::NowPlaying;
    fs.playbackActive = true;
    fs.playbackDurationMs = 180'000;
    fs.playbackPositionMs = 2'000;
    fs.activeRichLyrics.synced = true;
    fs.activeRichLyrics.source = ot::lyrics::kSourceBetterLyrics;
    fs.activeRichLyrics.lines.push_back({1'000, 4'000, L"Line one"});
    fs.activeRichLyrics.lines.push_back({5'000, 9'000, L"Line two"});

    EXPECT(handleShellTestInput(
        fs, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Like, true, 0, true}));
    EXPECT(ot::ui::shellOverlayOpen(fs, ot::ui::ShellOverlayId::LyricsFullscreen));
    EXPECT(fs.requestToggleLyricsFullscreen);

    EXPECT(handleShellTestInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L'[', ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L']', ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(fs, {ot::ui::ShellInputKind::Character, 0, 0, L']', ot::ui::ShellKey::Other}));
    EXPECT_EQ(fs.requestLyricsOffsetDeltaMs, 250);

    // Click second line inside fullscreen center stack to seek.
    EXPECT(handleShellTestInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 640.0f, 440.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(fs.requestSeekMs == 5'000);

    EXPECT(handleShellTestInput(fs, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(fs, ot::ui::ShellOverlayId::LyricsFullscreen));
    EXPECT(fs.route == ot::ui::Route::NowPlaying);

    // 4. Wrong lyrics? picker modal & Sync Studio align/fetch/preview-seek
    ot::ui::openShellOverlay(fs, ot::ui::ShellOverlayId::LyricsPicker);
    ot::lyrics::LyricsHit hit;
    hit.id = 42;
    hit.title = "Song";
    hit.artist = "Artist";
    hit.source = ot::lyrics::kSourceLrclib;
    hit.synced = true;
    fs.lyricsPickerChoices = {hit};
    EXPECT(handleShellTestInput(
        fs, {ot::ui::ShellInputKind::PointerUp, 640.0f, 246.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!ot::ui::shellOverlayOpen(fs, ot::ui::ShellOverlayId::LyricsPicker));
    EXPECT_EQ(fs.requestSelectLyricsHitIndex, 0);

    fs.route = ot::ui::Route::SyncStudio;
    EXPECT(fs.lyricsEditor.load({{1'000, L"Alpha"}, {5'000, L"Beta"}}));
    EXPECT(clickControlByTooltip(fs, L"sync-studio.align-clipboard"));
    EXPECT(fs.requestSyncAlignClipboard);
    EXPECT(clickControlByTooltip(fs, L"sync-studio.fetch-online"));
    EXPECT(fs.requestSyncImportOnline);
    EXPECT(activateControlByTooltip(fs, L"sync-studio.step.2"));
    EXPECT(fs.lyricsEditor.step() == ot::lyrics::SyncStep::Preview);
    fs.requestSeekMs = -1;
    auto* syncList = findControlByTooltip<ot::ui::Widget>(fs, L"sync-studio.lyric-lines");
    EXPECT(syncList != nullptr);
    if (syncList) {
        const auto r = syncList->rect();
        EXPECT(clickRetainedRect(fs, syncList,
                                 {r.left, r.top + 56.0f + 6.0f, r.right, r.top + 56.0f + 42.0f}));
    }
    EXPECT_EQ(fs.requestSeekMs, int64_t{5'000});
}

void testPhoneRemoteSettingsAndQrModal() {
    ot::ui::ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 800;
    state.remotePairingUrl = L"http://192.168.1.42:48484/#p=testsecret123456";
    state.remoteUrl = L"http://192.168.1.42:48484";
    state.remotePairingSecret = L"testsecret123456";

    EXPECT(ot::ui::scrollSettingsToCard(state, "remote-server"));
    EXPECT(state.route == ot::ui::Route::Settings);

    EXPECT(clickControlByTooltip(state, L"settings.remote-enabled"));
    EXPECT(state.remoteEnabled);
    EXPECT(state.requestRemoteSettingsChange);
    state.requestRemoteSettingsChange = false;

    EXPECT(focusControlByTooltip(state, L"settings.remote-qr"));
    ot::ui::Widget* qrTrigger = ot::ui::shellUiWindow(state)->focusedWidget();
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Enter}));
    EXPECT(ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RemoteQr));
    EXPECT(ot::ui::shellUiWindow(state)->hasModal());
    EXPECT(ot::ui::shellUiWindow(state)->focusedWidget() != qrTrigger);
    EXPECT(!state.remoteQrMatrix.empty());
    EXPECT(state.remoteQrMatrix.size >= 21);

    const float modalScrollBefore =
        state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Wheel, 1200.0f, 710.0f, 0,
                                       ot::ui::ShellKey::Other, false, -120}));
    EXPECT_EQ(state.scrolls[static_cast<std::size_t>(ot::ui::ScrollSurface::Settings)].targetOffset,
              modalScrollBefore);

    // Panel centered in 1280x800 (460x520 -> left=410, top=140, bottom=660): New code button at (480, 624).
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 480.0f, 624.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestRemoteRotateSecret);
    state.requestRemoteRotateSecret = false;

    // Escape closes QR modal cleanly.
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RemoteQr));
    EXPECT(!ot::ui::shellUiWindow(state)->hasModal());
    EXPECT_EQ(ot::ui::shellUiWindow(state)->focusedWidget(), qrTrigger);

    state.remotePairedDevices.push_back({"dev1a2b3c4d5e6f7", L"iPhone \xC2\xB7 Safari", L"Connected now", true});
    if (auto* window = ot::ui::shellUiWindow(state)) ot::ui::syncShellWindow(*window, state);
    EXPECT(activateControlByTooltip(state, L"settings.remote-revoke.dev1a2b3c4d5e6f7"));
    EXPECT_EQ(state.requestRemoteRevokeDeviceId, std::string("dev1a2b3c4d5e6f7"));
    state.requestRemoteRevokeDeviceId.clear();
    state.remotePairedDevices[0] = {"dev7f6e5d4c3b2a1", L"Updated phone", L"Seen just now", false};
    if (auto* window = ot::ui::shellUiWindow(state)) ot::ui::syncShellWindow(*window, state);
    EXPECT(findControlByTooltip<ot::ui::Button>(state, L"settings.remote-revoke.dev7f6e5d4c3b2a1") != nullptr);
    EXPECT(findPageControl<ot::ui::Label>(state, [](const auto& label) {
        return label.text() == L"Updated phone";
    }) != nullptr);
    EXPECT(activateControlByTooltip(state, L"settings.remote-revoke.dev7f6e5d4c3b2a1"));
    EXPECT_EQ(state.requestRemoteRevokeDeviceId, std::string("dev7f6e5d4c3b2a1"));
}

void testRadioOverlaysAreWindowModals() {
    ot::ui::ShellState state;
    state.route = ot::ui::Route::Radio;
    auto* window = ot::ui::shellUiWindow(state);
    ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RadioCountryMenu);
    EXPECT(ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RadioCountryMenu));
    EXPECT(window && window->hasModal());
    if (window) window->runLayout();
    EXPECT(window && window->focusedWidget());
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RadioCountryMenu));
    EXPECT(window && !window->hasModal());

    ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RadioCountryMenu);
    state.route = ot::ui::Route::Home;
    if (window) ot::ui::syncShellWindow(*window, state);
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RadioCountryMenu));
    EXPECT(window && !window->hasModal());

    state.route = ot::ui::Route::Radio;
    ot::ui::openShellOverlay(state, ot::ui::ShellOverlayId::RadioCustomDialog);
    if (window) window->runLayout();
    EXPECT(ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RadioCustomDialog));
    EXPECT(window && dynamic_cast<ot::ui::TextBox*>(window->focusedWidget()));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::RadioCustomDialog));
    EXPECT(!state.radioCustomNameFocused && !state.radioCustomUrlFocused);
}

void testCastPodcastsAndSocialRoutes() {
    bool recognized = false;
    EXPECT(ot::ui::routeFromName("podcasts", &recognized) == ot::ui::Route::Podcasts && recognized);
    EXPECT(ot::ui::routeFromName("social", &recognized) == ot::ui::Route::Social && recognized);
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Podcasts), std::string_view("podcasts"));
    EXPECT_EQ(ot::ui::routeName(ot::ui::Route::Social), std::string_view("social"));

    ot::ui::ShellState state;
    // The retained cast trigger opens a modal, traps focus, and restores the trigger on close.
    EXPECT(focusRetainedAt(state, 912.0f, 756.0f));
    auto* window = ot::ui::shellUiWindow(state);
    ot::ui::Widget* castTrigger = window ? window->focusedWidget() : nullptr;
    EXPECT(castTrigger != nullptr);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 912.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::CastPicker));
    EXPECT(state.requestCastDiscover);
    EXPECT(window && window->hasModal());
    if (window) window->runLayout();
    ot::ui::Widget* castModalFocus = window ? window->focusedWidget() : nullptr;
    EXPECT(castModalFocus != nullptr && castModalFocus != castTrigger);
    state.requestCastDiscover = false;

    // A captured press released outside the scan button is cancelled without activation.
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerDown, 740.0f, 183.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(window && window->hasPointerCapture());
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerMove, 1000.0f, 700.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(handleShellTestInput(
        state, {ot::ui::ShellInputKind::PointerUp, 1000.0f, 700.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(window && !window->hasPointerCapture());
    EXPECT(!state.requestCastDiscover);
    if (window && castTrigger) {
        window->setFocus(castTrigger);
        EXPECT_EQ(window->focusedWidget(), castModalFocus);
    }

    state.castDevices.push_back({"cast:living", L"Living Room", L"192.168.1.50", "Chromecast", 0, false});
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 550.0f, 281.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestCastConnectId, std::string("cast:living"));
    state.requestCastConnectId.clear();

    state.castConnected = true;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 453.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestCastTogglePause);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 607.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.requestCastVolumeDelta, 10);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 820.0f, 600.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestCastDisconnect);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Escape}));
    EXPECT(!ot::ui::shellOverlayOpen(state, ot::ui::ShellOverlayId::CastPicker));
    EXPECT(window && !window->hasModal());
    EXPECT_EQ(window ? window->focusedWidget() : nullptr, castTrigger);

}

void testVirtualPodcastRowsAndRevisions() {
    using namespace ot::ui;
    ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 700;
    state.route = Route::Podcasts;
    for (int i = 0; i < 2200; ++i) {
        ShellState::PodcastEpisodeUiState ep;
        ep.id = "episode-" + std::to_string(i);
        ep.title = L"Episode " + std::to_wstring(i);
        state.podcastEpisodes.push_back(std::move(ep));
    }
    auto* window = shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    window->runLayout();
    auto* list = findPageControl<detail::PodcastEpisodeList>(state, [](const auto&) { return true; });
    EXPECT(list && !list->children().empty() && list->children().size() < 12);
    if (!list || list->children().empty()) return;
    // At this width all three actions fit on one line.
    EXPECT(std::abs(list->rect().height() - (2200.f * 153.f + 2199.f * 16.f)) < 1.f);
    std::vector<Widget*> stops;
    collectRetainedFocusStops(list->children().front().get(), true, stops);
    EXPECT(stops.size() == 3);
    if (stops.empty()) return;
    window->focusByKeyboard(stops.back());
    EXPECT(window->keyDown(VK_TAB));
    Widget* next = window->focusedWidget();
    EXPECT(next && next != stops.back());
    EXPECT(next && next->parent() != stops.back()->parent());

    ScrollView* scroll = nullptr;
    for (auto* p = list->parent(); p; p = p->parent())
        if (auto* candidate = dynamic_cast<ScrollView*>(p)) { scroll = candidate; break; }
    EXPECT(scroll != nullptr);
    if (!scroll) return;
    scroll->scrollTo(scroll->maxScroll() * 0.5f, false);
    syncShellWindow(*window, state);
    EXPECT(window->focusedWidget() == next);
    EXPECT(list->children().size() < 14);
    EXPECT(scroll->scrollY() > 10000.f);
    EXPECT(scroll->maxScroll() >= list->rect().height() - scroll->rect().height());
    EXPECT(window->keyDown(VK_TAB));
    EXPECT(window->focusedWidget() != next);

    // A same-size edit must invalidate the retained route immediately.
    state.podcastEpisodes[1000].title = L"Updated episode";
    ++state.podcastDataRevision;
    syncShellWindow(*window, state);
    list = findPageControl<detail::PodcastEpisodeList>(state, [](const auto&) { return true; });
    EXPECT(list && list->children().size() < 14);
    // Return to the first row and verify an in-place update is rendered.
    state.podcastEpisodes[0].title = L"Updated first episode";
    ++state.podcastDataRevision;
    scroll->scrollTo(0.f, false);
    auto& sc = state.scrolls[static_cast<std::size_t>(ScrollSurface::Podcasts)];
    sc.offset = sc.targetOffset = 0.f;
    syncShellWindow(*window, state);
    EXPECT(findPageControl<Label>(state, [](const auto& l) { return l.text() == L"Updated first episode"; }) != nullptr);
}

void testRetainedPodcastsSocialProfilePages() {
    using namespace ot::ui;
    frame::begin(43'000.0);

    ShellState podcasts;
    podcasts.windowWidth = 1280;
    podcasts.windowHeight = 600;
    podcasts.route = Route::Podcasts;
    podcasts.podcastStatus = L"Ready to search";
    podcasts.podcastMeteredConnection = true;
    podcasts.podcastSavedTimeMs = 90'000;
    auto* podcastWindow = shellUiWindow(podcasts);
    EXPECT(podcastWindow != nullptr);
    if (!podcastWindow) return;
    podcastWindow->runLayout();

    auto* query = findPageControl<TextBox>(podcasts, [](const auto& box) {
        return box.tooltip() == L"podcast.query";
    });
    EXPECT(query != nullptr);
    EXPECT(query && clickRetainedRect(podcasts, query, query->rect()));
    EXPECT(podcasts.podcastQueryFocused);
    for (wchar_t ch : std::wstring_view(L"science"))
        EXPECT(handleShellTestInput(podcasts,
            {ShellInputKind::Character, 0, 0, ch, ShellKey::Other}));
    EXPECT_EQ(podcasts.podcastQuery, std::wstring(L"science"));
    EXPECT(handleShellTestInput(podcasts, {ShellInputKind::Key, 0, 0, 0, ShellKey::Enter}));
    EXPECT(podcasts.requestPodcastSearch);

    ShellState::PodcastShowUiState show;
    show.feedUrl = "https://feeds.example.com/science.xml";
    show.name = L"Science Weekly";
    show.publisher = L"Example Audio";
    show.description = L"A weekly science podcast with a long description for retained wrapping.";
    podcasts.podcastShows.push_back(show);
    ShellState::PodcastEpisodeUiState episode;
    episode.id = "episode-1";
    episode.showId = show.feedUrl;
    episode.showName = show.name;
    episode.title = L"Black Holes";
    episode.dateLabel = L"Today";
    episode.durationLabel = L"20 min";
    episode.durationMs = 1'200'000;
    episode.progressMs = 315'000;
    episode.chaptersUrl = L"https://feeds.example.com/chapters.json";
    episode.chapters = {{L"Introduction", 0, 60'000}, {L"Event Horizon", 60'000, 300'000}};
    podcasts.podcastEpisodes.push_back(episode);
    auto withoutChapters = episode;
    withoutChapters.id = "episode-no-chapters";
    withoutChapters.title = L"Episode without chapter timestamps";
    withoutChapters.progressMs = 0;
    withoutChapters.chapters.clear();
    podcasts.podcastEpisodes.push_back(withoutChapters);

    query = findPageControl<TextBox>(podcasts, [](const auto& box) {
        return box.tooltip() == L"podcast.query";
    });
    auto* currentWindow = shellUiWindow(podcasts);
    EXPECT(query && currentWindow && currentWindow->focusedWidget() == query);
    EXPECT_EQ(query ? query->text() : std::wstring{}, std::wstring(L"science"));
    auto* progress = findPageControl<Widget>(podcasts, [](const auto& widget) {
        return widget.tooltip() == L"podcast.episode-progress";
    });
    EXPECT(progress && progress->rect().width() > 0.0f && progress->rect().height() == 4.0f);
    EXPECT(clickPageButton(podcasts, L"Subscribe"));
    EXPECT_EQ(podcasts.requestPodcastToggleSubscribeUrl, show.feedUrl);
    EXPECT(clickPageButton(podcasts, L"Open show"));
    EXPECT_EQ(podcasts.requestPodcastOpenFeedUrl, show.feedUrl);
    EXPECT_EQ(podcasts.selectedPodcastFeedUrl, show.feedUrl);
    EXPECT(clickPageButton(podcasts, L"Resume"));
    EXPECT_EQ(podcasts.requestPodcastPlayEpisodeId, std::string("episode-1"));
    EXPECT_EQ(podcasts.requestPodcastPlayStartMs, int64_t{315'000});
    EXPECT(clickPageButton(podcasts, L"Download"));
    EXPECT_EQ(podcasts.requestPodcastDownloadEpisodeId, std::string("episode-1"));
    EXPECT(clickPageButton(podcasts, L"Mark done"));
    EXPECT_EQ(podcasts.requestPodcastTogglePlayedEpisodeId, std::string("episode-1"));
    EXPECT(clickPageButton(podcasts, L"Chapters"));
    EXPECT_EQ(podcasts.expandedChaptersEpisodeId, std::string("episode-1"));
    auto* chapter = findPageControl<Button>(podcasts, [](const auto& button) {
        return button.label().find(L"Event Horizon") != std::wstring::npos;
    });
    EXPECT(chapter && clickRetainedRect(podcasts, chapter, chapter->rect()));
    EXPECT_EQ(podcasts.requestPodcastPlayEpisodeId, std::string("episode-1"));
    EXPECT_EQ(podcasts.requestPodcastPlayStartMs, int64_t{60'000});
    auto* noChapterToggle = findPageControl<Button>(podcasts, [](const auto& button) {
        return button.label() == L"Chapters";
    });
    EXPECT(noChapterToggle && clickRetainedRect(podcasts, noChapterToggle, noChapterToggle->rect()));
    EXPECT_EQ(podcasts.requestPodcastLoadChaptersEpisodeId, std::string("episode-no-chapters"));
    EXPECT(findPageControl<Label>(podcasts, [](const auto& label) {
        return label.text() == L"No chapter timestamps were found for this episode.";
    }) != nullptr);
    podcasts.selectedPodcastFeedUrl.clear();
    if (auto* w = shellUiWindow(podcasts)) syncShellWindow(*w, podcasts);
    EXPECT(clickPageButton(podcasts, L"Import OPML"));
    EXPECT(podcasts.requestPodcastImportOpml);
    EXPECT(clickPageButton(podcasts, L"Export OPML"));
    EXPECT(podcasts.requestPodcastExportOpml);

    podcasts.podcastEpisodes[0].downloaded = true;
    podcasts.podcastEpisodes[0].completed = true;
    podcasts.podcastEpisodes[0].progressMs = 0;
    ++podcasts.podcastDataRevision;
    syncShellWindow(*podcastWindow, podcasts);
    EXPECT(findPageControl<Button>(podcasts, [](const auto& button) {
        return button.label() == L"Delete download";
    }) != nullptr);
    EXPECT(findPageControl<Button>(podcasts, [](const auto& button) {
        return button.label() == L"Mark unplayed";
    }) != nullptr);
    EXPECT(clickPageButton(podcasts, L"Delete download"));
    EXPECT_EQ(podcasts.requestPodcastDeleteDownloadEpisodeId, std::string("episode-1"));
    EXPECT(clickPageButton(podcasts, L"Mark unplayed"));
    EXPECT_EQ(podcasts.requestPodcastTogglePlayedEpisodeId, std::string("episode-1"));
    EXPECT(clickPageButton(podcasts, L"Top Charts"));
    EXPECT_EQ(podcasts.podcastTab, 1);
    EXPECT(podcasts.requestPodcastCharts);
    ShellState::PodcastShowUiState discover = show;
    discover.feedUrl = "https://feeds.example.com/charts.xml";
    discover.name = L"Chart Leader";
    podcasts.podcastDiscoverShows.push_back(discover);
    ++podcasts.podcastDataRevision;
    EXPECT(findPageControl<Button>(podcasts, [](const auto& button) {
        return button.label() == L"Subscribe";
    }) != nullptr);
    EXPECT(clickPageButton(podcasts, L"Downloaded"));
    EXPECT_EQ(podcasts.podcastTab, 2);
    for (int i = 0; i < 18; ++i) {
        auto extra = episode;
        extra.id = "episode-scroll-" + std::to_string(i);
        extra.title = L"Scrollable episode " + std::to_wstring(i);
        extra.chapters.clear();
        extra.chaptersUrl.clear();
        podcasts.podcastEpisodes.push_back(std::move(extra));
    }
    ++podcasts.podcastDataRevision;
    syncShellWindow(*podcastWindow, podcasts);
    EXPECT(handleShellTestInput(podcasts,
        {ShellInputKind::Wheel, 900, 460, 0, ShellKey::Other, false, -120}));
    EXPECT(podcasts.scrolls[static_cast<std::size_t>(ScrollSurface::Podcasts)].targetOffset > 0.0f);

    ShellState social;
    social.windowWidth = 1280;
    social.windowHeight = 600;
    social.route = Route::Social;
    auto* socialWindow = shellUiWindow(social);
    EXPECT(socialWindow != nullptr);
    if (!socialWindow) return;
    socialWindow->runLayout();
    auto* desktopJam = findPageControl<Button>(social, [](const auto& button) {
        return button.label() == L"Start Jam";
    });
    auto* desktopBlend = findPageControl<Button>(social, [](const auto& button) {
        return button.label() == L"New Blend";
    });
    EXPECT(desktopJam && desktopBlend &&
           desktopBlend->toWindow(desktopBlend->rect()).left > desktopJam->toWindow(desktopJam->rect()).left);
    ShellState compactSocial;
    compactSocial.windowWidth = 720;
    compactSocial.windowHeight = 600;
    compactSocial.route = Route::Social;
    auto* compactSocialWindow = shellUiWindow(compactSocial);
    EXPECT(compactSocialWindow != nullptr);
    if (compactSocialWindow) compactSocialWindow->runLayout();
    auto* compactJam = findPageControl<Button>(compactSocial, [](const auto& button) {
        return button.label() == L"Start Jam";
    });
    auto* compactBlend = findPageControl<Button>(compactSocial, [](const auto& button) {
        return button.label() == L"New Blend";
    });
    EXPECT(compactJam && compactBlend &&
           compactBlend->toWindow(compactBlend->rect()).top > compactJam->toWindow(compactJam->rect()).top);
    EXPECT(clickPageButton(social, L"Start Jam"));
    EXPECT(social.requestJamStartHost);
    auto* jamInvite = findPageControl<TextBox>(social, [](const auto& box) {
        return box.tooltip() == L"social.jam-invite";
    });
    EXPECT(jamInvite && clickRetainedRect(social, jamInvite, jamInvite->rect()));
    for (wchar_t ch : std::wstring_view(L"omnitune://jam/room"))
        EXPECT(handleShellTestInput(social,
            {ShellInputKind::Character, 0, 0, ch, ShellKey::Other}));
    EXPECT_EQ(social.jamInviteInput, std::wstring(L"omnitune://jam/room"));
    EXPECT(handleShellTestInput(social, {ShellInputKind::Key, 0, 0, 0, ShellKey::Enter}));
    EXPECT(social.requestJamJoin);
    EXPECT(clickPageButton(social, L"New Blend"));
    EXPECT(social.requestBlendCreate);
    auto* blendInvite = findPageControl<TextBox>(social, [](const auto& box) {
        return box.tooltip() == L"social.blend-invite";
    });
    EXPECT(blendInvite && clickRetainedRect(social, blendInvite, blendInvite->rect()));
    for (wchar_t ch : std::wstring_view(L"omnitune://blend/friend"))
        EXPECT(handleShellTestInput(social,
            {ShellInputKind::Character, 0, 0, ch, ShellKey::Other}));
    EXPECT_EQ(social.blendInviteInput, std::wstring(L"omnitune://blend/friend"));
    EXPECT(handleShellTestInput(social, {ShellInputKind::Key, 0, 0, 0, ShellKey::Enter}));
    EXPECT(social.requestBlendJoin);

    social.jamActive = true;
    social.jamIsHost = true;
    social.jamConnected = true;
    social.jamRoomCode = L"ROOM42";
    social.jamInviteLink = L"omnitune://jam/ROOM42";
    social.jamMembers.push_back({"host", L"Host", true, true});
    for (int i = 0; i < 18; ++i)
        social.jamMembers.push_back({"guest-" + std::to_string(i), L"Guest " + std::to_wstring(i), true, false});
    auto* retainedBlendInvite = findPageControl<TextBox>(social, [](const auto& box) {
        return box.tooltip() == L"social.blend-invite";
    });
    auto* currentSocialWindow = shellUiWindow(social);
    EXPECT(!social.jamInviteFocused && social.blendInviteFocused);
    EXPECT(retainedBlendInvite && currentSocialWindow && currentSocialWindow->focusedWidget() == retainedBlendInvite);
    EXPECT(clickPageButton(social, L"Copy invite"));
    EXPECT(social.requestJamCopyInvite);
    EXPECT(clickPageButton(social, L"New invite link"));
    EXPECT(social.requestJamRotateInvite);
    EXPECT(clickPageButton(social, L"Guests control: On"));
    EXPECT(social.requestJamToggleGuestsControl);
    auto* kick = findPageControl<Button>(social, [](const auto& button) {
        return button.label() == L"Remove member";
    });
    EXPECT(kick && clickRetainedRect(social, kick, kick->rect()));
    EXPECT(!social.requestJamKickMemberId.empty());
    EXPECT(clickPageButton(social, L"Leave Jam"));
    EXPECT(social.requestJamLeave);

    ShellState::BlendRecordUiState blend;
    blend.id = "blend-retained";
    blend.link = L"omnitune://blend/retained";
    blend.membersLabel = L"Alice + Bob";
    blend.matchPercent = 82;
    blend.sharedCount = 18;
    for (int i = 0; i < 18; ++i)
        blend.rows.push_back({"track-" + std::to_string(i), L"Mix track " + std::to_wstring(i),
                              L"Artist", L"Album", i < 4, 180'000});
    social.blendRecords.push_back(blend);
    social.selectedBlendId = blend.id;
    EXPECT(clickPageButton(social, L"Play Mix"));
    EXPECT_EQ(social.requestBlendPlayId, blend.id);
    EXPECT(clickPageButton(social, L"Refresh"));
    EXPECT_EQ(social.requestBlendRefreshId, blend.id);
    EXPECT(clickPageButton(social, L"Leave"));
    EXPECT_EQ(social.requestBlendLeaveId, blend.id);
    EXPECT(handleShellTestInput(social,
        {ShellInputKind::Wheel, 900, 460, 0, ShellKey::Other, false, -120}));
    EXPECT(social.scrolls[static_cast<std::size_t>(ScrollSurface::Social)].targetOffset > 0.0f);
    social.jamIsHost = false;
    EXPECT(findPageControl<Button>(social, [](const auto& button) {
        return button.label() == L"New invite link" || button.label().find(L"Guests control:") == 0 ||
               button.label() == L"Remove member";
    }) == nullptr);

    ShellState disconnected;
    disconnected.route = Route::Profile;
    disconnected.profileStatus = L"Connect Spotify to view your public profile.";
    EXPECT(clickPageButton(disconnected, L"Connect Spotify"));
    EXPECT(disconnected.requestSpotifyLogin);

    ShellState failed;
    failed.route = Route::Profile;
    failed.profileId = "spotify:user:failed";
    failed.profileStatus = L"Profile request failed";
    EXPECT(clickPageButton(failed, L"Retry profile"));
    EXPECT(failed.requestLoadProfile && failed.profileLoading);
    EXPECT(findPageControl<Label>(failed, [](const auto& label) {
        return label.text() == L"Loading your Spotify profile…";
    }) != nullptr);

    ShellState profile;
    profile.windowWidth = 1280;
    profile.windowHeight = 600;
    profile.route = Route::Profile;
    profile.profileId = "spotify:user:retained";
    profile.profileName = L"Retained Profile";
    profile.profileUsername = L"retained";
    profile.profileFollowers = 1250;
    profile.profileFollowing = 320;
    profile.profilePublicPlaylists = 7;
    profile.profileVerified = true;
    for (int i = 0; i < 8; ++i)
        profile.profilePlaylists.push_back({"spotify:playlist:" + std::to_string(i),
            L"Playlist " + std::to_wstring(i), L"Retained Profile", L"", 12 + i});
    EXPECT(findPageControl<Label>(profile, [](const auto& label) {
        return label.text().find(L"Retained Profile") != std::wstring::npos;
    }) != nullptr);
    EXPECT(findPageControl<Button>(profile, [](const auto& button) {
        return button.label() == L"Playlist 5";
    }) != nullptr);
    EXPECT(findPageControl<Button>(profile, [](const auto& button) {
        return button.label() == L"Playlist 6";
    }) == nullptr);
    EXPECT(handleShellTestInput(profile,
        {ShellInputKind::Wheel, 900, 460, 0, ShellKey::Other, false, -120}));
    EXPECT(profile.scrolls[static_cast<std::size_t>(ScrollSurface::Profile)].targetOffset > 0.0f);
    EXPECT(clickPageButton(profile, L"Playlist 2"));
    EXPECT(profile.route == Route::Album);
    EXPECT(profile.albumBackRoute == Route::Profile);
    EXPECT_EQ(profile.requestOpenAlbumId, std::string("spotify:playlist:2"));
}

void testTitleBarLayoutAndAccountMenu() {
    using ot::ui::TitleBarLayout;
    const TitleBarLayout desktop(1280.0f);
    EXPECT(desktop.back.contains(142.0f, 20.0f));
    EXPECT(desktop.forward.contains(168.0f, 20.0f));
    EXPECT(desktop.account.contains(300.0f, 20.0f));
    EXPECT(desktop.minimize.contains(1180.0f, 20.0f));
    EXPECT(desktop.maximize.contains(1220.0f, 20.0f));
    EXPECT(desktop.close.contains(1260.0f, 20.0f));
    EXPECT(!desktop.isControl(700.0f, 20.0f)); // draggable space
    EXPECT(!desktop.isControl(1220.0f, 35.0f));
    const TitleBarLayout compact(599.0f);
    EXPECT(compact.back.empty() && compact.forward.empty());
    EXPECT(compact.account.right <= compact.minimize.left);
    EXPECT(compact.account.contains(150.0f, 20.0f));
    EXPECT(!TitleBarLayout(600.0f).back.empty());
    const TitleBarLayout tiny(270.0f);
    EXPECT(tiny.account.empty());
    EXPECT(tiny.maximize.right <= tiny.close.left);

    ot::ui::frame::begin(10'000.0);
    ot::ui::ShellState state;
    auto* window = ot::ui::shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    EXPECT(focusRetainedAt(state, 300.0f, 20.0f));
    auto* account = window->focusedWidget();
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(window->hasModal());
    EXPECT(window->keyDown(VK_ESCAPE));
    EXPECT(!window->hasModal());
    EXPECT_EQ(window->focusedWidget(), account);
    EXPECT(focusRetainedAt(state, 142.0f, 20.0f) == false); // empty history is not a tab stop
    state.route = ot::ui::Route::Library;
    state.routeBackStack.push_back(ot::ui::Route::Home);
    ot::ui::syncShellWindow(*window, state);
    EXPECT(focusRetainedAt(state, 142.0f, 20.0f));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(state.route == ot::ui::Route::Home);
    ot::ui::syncShellWindow(*window, state);
    EXPECT(window->mouseDown({300.0f, 20.0f}));
    window->cancelPointerCapture();
    window->mouseUp({300.0f, 20.0f});
    EXPECT(!window->hasModal());
    EXPECT(!window->hasPointerCapture());

    EXPECT(focusRetainedAt(state, 300.0f, 20.0f));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(window->keyDown(VK_HOME));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(state.requestSpotifyLogin);
    state.requestSpotifyLogin = false;
    state.activeSpotifyAccountId = "first";
    state.spotifyAccountName = L"First";
    state.spotifyAccounts = {{"first", L"First"}, {"second", L"Second"}};
    state.profileId = "someone-else";
    ot::ui::syncShellWindow(*window, state);
    EXPECT(focusRetainedAt(state, 300.0f, 20.0f));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(window->keyDown(VK_HOME));
    EXPECT(window->keyDown(VK_DOWN));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT_EQ(state.requestSpotifySwitchAccountId, std::string("second"));
    EXPECT(focusRetainedAt(state, 300.0f, 20.0f));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(window->keyDown(VK_HOME));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(state.route == ot::ui::Route::Profile);
    EXPECT(state.profileId.empty());
    EXPECT(state.requestLoadProfile);

    EXPECT(focusRetainedAt(state, 1220.0f, 20.0f));
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(state.requestWindowAction == ot::ui::WindowAction::MaximizeRestore);
}

void testResponsiveSidebar() {
    using namespace ot::ui;
    frame::begin(20'000.0);
    EXPECT_EQ(SidebarLayout(599, 240, false).width, 0.0f);
    EXPECT(SidebarLayout(599, 240, false).compact);
    EXPECT_EQ(SidebarLayout(600, 420, false).width, 200.0f);
    EXPECT_EQ(SidebarLayout(900, 420, false).width, 420.0f);
    EXPECT_EQ(SidebarLayout(900, 420, true).width, 72.0f);
    float width = 240;
    bool collapsed = false;
    SidebarLayout::resize(149, 900, width, collapsed);
    EXPECT(collapsed);
    SidebarLayout::resize(155, 900, width, collapsed);
    EXPECT(collapsed);
    SidebarLayout::resize(161, 900, width, collapsed);
    EXPECT(!collapsed && width == 200);

    ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 800;
    for (int i = 0; i < 40; ++i) {
        decltype(state.localPlaylists)::value_type playlist;
        playlist.id = "sidebar-" + std::to_string(i);
        playlist.name = L"Playlist " + std::to_wstring(i);
        state.localPlaylists.push_back(std::move(playlist));
    }
    auto* wnd = shellUiWindow(state);
    EXPECT(wnd != nullptr);
    if (!wnd) return;
    EXPECT(wnd->mouseDown({240, 300}));
    wnd->mouseMove({350, 300});
    syncShellWindow(*wnd, state);
    EXPECT_EQ(state.sidebarWidth, 350.0f);
    wnd->cancelPointerCapture();
    syncShellWindow(*wnd, state);
    EXPECT_EQ(state.sidebarWidth, 240.0f);
    EXPECT(!state.requestSidebarPreferencesChange);
    EXPECT(wnd->mouseDown({240, 300}));
    wnd->mouseMove({350, 300});
    state.windowWidth = 599;
    syncShellWindow(*wnd, state);
    EXPECT(!wnd->hasPointerCapture());
    EXPECT_EQ(state.sidebarWidth, 240.0f);
    state.windowWidth = 1280;
    syncShellWindow(*wnd, state);
    EXPECT(wnd->mouseDown({240, 300}));
    wnd->mouseMove({330, 300});
    syncShellWindow(*wnd, state);
    wnd->mouseUp({330, 300});
    EXPECT_EQ(state.sidebarWidth, 330.0f);
    EXPECT(state.requestSidebarPreferencesChange);
    state.requestSidebarPreferencesChange = false;
    syncShellWindow(*wnd, state);
    EXPECT(wnd->mouseDown({310, 188}));
    wnd->mouseUp({310, 188});
    syncShellWindow(*wnd, state);
    EXPECT(state.sidebarCollapsed);
    EXPECT(state.requestSidebarPreferencesChange);
    EXPECT(wnd->mouseDown({50, 188}));
    wnd->mouseUp({50, 188});
    syncShellWindow(*wnd, state);
    EXPECT(!state.sidebarCollapsed);
    EXPECT(wnd->mouseDown({330, 300}, MouseButton::Left, 2));
    wnd->mouseUp({330, 300});
    syncShellWindow(*wnd, state);
    EXPECT(state.sidebarCollapsed);
    EXPECT(wnd->mouseDown({72, 300}, MouseButton::Left, 2));
    wnd->mouseUp({72, 300});
    syncShellWindow(*wnd, state);
    EXPECT(!state.sidebarCollapsed);

    EXPECT(wnd->wheel({100, 350}, -3, 0));
    frame::begin(21'000.0);
    syncShellWindow(*wnd, state);
    EXPECT(state.sidebarScrollOffset > 0);
    auto findPlaylist = [&](auto&& self, Widget* node) -> Widget* {
        if (node->tooltip() == L"Playlist 39") return node;
        for (const auto& child : node->children())
            if (auto* found = self(self, child.get())) return found;
        return nullptr;
    };
    auto* last = findPlaylist(findPlaylist, wnd->root());
    EXPECT(last != nullptr);
    if (last) {
        wnd->focusByKeyboard(last);
        frame::begin(22'000.0);
        syncShellWindow(*wnd, state);
        EXPECT(wnd->focusedWidget() == last);
        const auto bounds = last->toWindow(last->focusRect());
        EXPECT(bounds.bottom <= 654.5f);
        state.sidebarWidth = 320;
        syncShellWindow(*wnd, state);
        last = findPlaylist(findPlaylist, wnd->root());
        EXPECT(last && wnd->focusedWidget() == last);
        EXPECT(wnd->keyDown(VK_RETURN));
        EXPECT(state.route == Route::Playlists);
        EXPECT_EQ(state.selectedPlaylistId, std::string("sidebar-39"));
    }
    state.windowWidth = 599;
    syncShellWindow(*wnd, state);
    EXPECT(wnd->mouseDown({225, 770}));
    wnd->mouseUp({225, 770});
    syncShellWindow(*wnd, state);
    EXPECT(state.route == Route::Search);
    EXPECT(wnd->mouseDown({560, 770}));
    wnd->mouseUp({560, 770});
    EXPECT(wnd->hasModal());
    wnd->keyDown(VK_ESCAPE);
    state.windowWidth = 600;
    syncShellWindow(*wnd, state);
    EXPECT(!wnd->hasModal());
    frame::begin();
}

void testTitleBarHistoryAndPlayerBarParityControls() {
    ot::ui::ShellState state;
    // TitleBar Back/Forward chevrons are no-ops when history stacks are empty.
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 142.0f, 20.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 168.0f, 20.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);

    state.route = ot::ui::Route::Library;
    state.routeBackStack = {ot::ui::Route::Home, ot::ui::Route::Search};
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 142.0f, 20.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Search);
    EXPECT(state.routeNavigatingFromHistory);
    EXPECT_EQ(state.routeForwardStack.size(), static_cast<std::size_t>(1));
    EXPECT(state.routeForwardStack.back() == ot::ui::Route::Library);

    state.routeNavigatingFromHistory = false;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 168.0f, 20.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Library);
    EXPECT(state.routeNavigatingFromHistory);
    EXPECT_EQ(state.routeBackStack.size(), static_cast<std::size_t>(2));

    // PlayerBar Social button & Expand toggle.
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 876.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Social);
    state.routeBackStack.push_back(ot::ui::Route::Social);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 1244.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::NowPlaying);
    EXPECT(clickNow(state, nowLayout(state).close));    EXPECT(state.route == ot::ui::Route::Social);

    // PlayerBar VolumeBar drag (PointerDown -> PointerMove -> PointerUp).
    state.requestAudioSettingsChange = false;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerDown, 1113.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.volumeDragging);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerMove, 1074.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT_EQ(state.volumePercent, 0);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 1152.0f, 756.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(!state.volumeDragging);
    EXPECT_EQ(state.volumePercent, 100);
    EXPECT(state.requestAudioSettingsChange);
}

void testNarrowWindowResponsiveBounds() {
    ot::ui::ShellState state;
    state.windowWidth = 960;
    state.windowHeight = 600;
    // content = {288, 48, 912, 496} (624x448), playerTop = 512.

    // PlayerBar at 960x600: Track and Like stay inside left cluster and clear Shuffle [279..313].
    state.playbackActive = true;
    state.nowPlayingTitle = L"Narrow Window Song";
    state.nowPlayingArtist = L"Responsive Artist";
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 271.0f, 545.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestShuffleToggle);
    EXPECT(state.route != ot::ui::Route::NowPlaying);
    state.requestToggleLike = false;
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 210.0f, 556.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.requestToggleLike);
    EXPECT(state.route != ot::ui::Route::NowPlaying);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 140.0f, 556.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::NowPlaying);
    state.route = ot::ui::Route::Home;

    // Search at 960x600 retains legacy provider search in More.
    state.route = ot::ui::Route::Search;
    EXPECT(clickSearchAdvancedOption(state, 2));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::Lyrics);
    EXPECT(clickSearchAdvancedOption(state, 1));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::MusicBrainz);

    // Library History actions remain usable at 960x600.
    state.route = ot::ui::Route::Library;
    state.libraryTab = ot::ui::LibraryTab::History;
    state.listenBrainzImportedCount = 5;
    ot::ui::LibraryHistoryRowState hist;
    hist.track = L"Track A";
    hist.artist = L"Artist A";
    hist.album = L"Album A";
    hist.durationMs = 180'000;
    state.libraryHistory.push_back(hist);
    EXPECT(clickPageButton(state, L"Analyse Now"));
    EXPECT(state.requestAnalyseNow);
    EXPECT(clickPageButton(state, L"Clear ListenBrainz"));
    EXPECT(state.requestClearListenBrainzHistory);
    EXPECT(clickPageButton(state, L"Year Review"));
    EXPECT(state.requestOpenYearReview);
    EXPECT(clickPageButton(state, L"Smart Lists"));
    EXPECT(state.route == ot::ui::Route::SmartLists);

    // SmartLists at 960x600: the retained rule field and Delete stay inside the page host.
    ot::core::SmartRuleList list;
    list.id = "list-1";
    list.name = "Chill";
    list.matchAll = true;
    state.smartRuleLists.push_back(list);
    state.smartListSelectedIndex = 0;
    auto* smartValue = findPageControl<ot::ui::TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"smartlist.value";
    });
    EXPECT(smartValue && clickRetainedRect(state, smartValue, smartValue->rect()));
    EXPECT(state.smartListValueFocused);
    EXPECT(clickPageButton(state, L"Delete list"));
    EXPECT(state.requestSmartListDelete);

    // Playlists detail 5-button toolbar fits inside [288..912] with Remove Cover on the right edge.
    state.route = ot::ui::Route::Playlists;
    ot::ui::LocalPlaylistRowState playlist;
    playlist.id = "pl-1";
    playlist.name = L"Mix";
    playlist.coverPath = L"cover.jpg";
    state.localPlaylists.push_back(playlist);
    state.selectedPlaylistId = "pl-1";
    EXPECT(clickPageButton(state, L"Remove Cover"));
    EXPECT(state.requestRemovePlaylistCover);
    EXPECT(clickPageButton(state, L"Delete"));
    EXPECT(state.requestDeletePlaylist);

    // StationMix at 960x600: retained tags input and queue action remain reachable.
    state.route = ot::ui::Route::StationMix;
    ot::ui::StationMixRowUiState mixRow;
    mixRow.title = L"Seed Song";
    mixRow.artist = L"Seed Artist";
    state.stationMixRecordings.push_back(mixRow);
    auto* stationTags = findPageControl<ot::ui::TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"stationmix.tags";
    });
    EXPECT(stationTags && clickRetainedRect(state, stationTags, stationTags->rect()));
    EXPECT(state.stationMixTagsFocused);
    auto* retainedQueue = findPageControl<ot::ui::Button>(state, [](const auto& button) {
        return button.label() == L"Queue generated tracks";
    });
    EXPECT(retainedQueue && retainedQueue->enabled());
    EXPECT(!state.stationMixRecordings.empty());
    EXPECT(retainedQueue && retainedQueue->focusable);
    if (retainedQueue) {
        auto queueBounds = retainedQueue->toWindow(retainedQueue->rect());
        auto* pageScroll = findPageControl<ot::ui::ScrollView>(state, [](const auto& view) {
            return view.rect().width() > 500.0f;
        });
        if (pageScroll) {
            const auto viewport = pageScroll->toWindow(pageScroll->rect());
            if (queueBounds.bottom > viewport.bottom || queueBounds.top < viewport.top)
                pageScroll->scrollTo(pageScroll->scrollY() + queueBounds.cy() - viewport.cy(), false);
        }
        queueBounds = retainedQueue->toWindow(retainedQueue->rect());
        const ot::ui::Point queuePoint{queueBounds.cx(), queueBounds.cy()};
        EXPECT(ot::ui::shellUiWindow(state)->hitTest(queuePoint) == retainedQueue);
        EXPECT(retainedPointer(state, queuePoint, ot::ui::ShellInputKind::PointerDown));
        EXPECT(retainedPointer(state, queuePoint, ot::ui::ShellInputKind::PointerUp));
    }
    EXPECT(state.requestStationMixQueue);

    // Settings compact 2-row header clears Sidebar and Title.
    state.route = ot::ui::Route::Settings;
    const auto initialTheme = state.themeMode;
    auto* settingsHeader = findControlByTooltip<ot::ui::Widget>(state, L"settings.header");
    EXPECT(settingsHeader && settingsHeader->preferredHeight(624.0f) == 116.0f);
    EXPECT(clickControlByTooltip(state, L"settings.theme-mode"));
    EXPECT(state.themeMode != initialTheme);
    EXPECT(clickControlByTooltip(state, L"settings.open-equalizer"));
    EXPECT(state.route == ot::ui::Route::Equalizer);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 48.0f, 80.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);

    // ThemeStudio at 960x600 (compact panel height < 510): Hue slider & Reduce Motion fit inside content.
    state.route = ot::ui::Route::ThemeStudio;
    state.requestThemeChange = false;
    state.reduceMotion = false;
    EXPECT(focusControlByTooltip(state, L"theme-studio.accent-picker"));
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0, 0, 0, ot::ui::ShellKey::Right}));
    EXPECT(state.requestThemeChange);
    EXPECT(clickControlByTooltip(state, L"theme-studio.reduce-motion"));
    EXPECT(state.reduceMotion);

    // Equalizer at 960x600 (compact height): Reset & band sliders fit above content.bottom = 496.
    state.route = ot::ui::Route::Equalizer;
    state.eqGainsDb[0] = 6.0f;
    EXPECT(clickControlByTooltip(state, L"equalizer.reset"));
    EXPECT(std::abs(state.eqGainsDb[0]) < 0.01f);
}

void testMotionTransitionsAndCoverFlights() {
    ot::ui::ShellState state;
    state.animationTimeMs = 1'000;
    state.route = ot::ui::Route::Library;
    state.routeBackStack.push_back(ot::ui::Route::Home);

    // TitleBar Back sets explicit reverse transition (-1) and captures navigation timestamp.
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 142.0f, 20.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.route == ot::ui::Route::Home);
    EXPECT_EQ(state.routeTransitionDirection, -1);
    EXPECT(state.routeTransitionDirectionExplicit);

    // Shared cover flight arms forward on playlist card selection and reverses on Back.
    state.route = ot::ui::Route::Playlists;
    ot::ui::LocalPlaylistRowState playlist;
    playlist.id = "pl-flight";
    playlist.name = L"Flight Mix";
    playlist.coverPath = L"cover.jpg";
    state.localPlaylists.push_back(playlist);
    EXPECT(clickLibraryCell(state, 0));
    EXPECT_EQ(state.selectedPlaylistId, std::string("pl-flight"));
    EXPECT(state.coverFlightArmed);
    EXPECT(!state.coverFlightReverse);
    EXPECT(state.coverFlightTargetRoute == ot::ui::Route::Playlists);
    EXPECT(state.coverFlightSource == L"cover.jpg");

    // Back from playlist detail arms reverse cover flight.
    EXPECT(clickPageButton(state, L"Back to Playlists"));
    EXPECT(state.selectedPlaylistId.empty());
    EXPECT(state.coverFlightArmed);
    EXPECT(state.coverFlightReverse);
    EXPECT(state.coverFlightTargetRoute == ot::ui::Route::Playlists);
}

void testSearchBoundedErrorAndRetryAndFilterReset() {
    ot::ui::ShellState state;
    state.windowWidth = 960;
    state.windowHeight = 600;
    state.route = ot::ui::Route::Search;
    state.query = L"daft punk";
    state.searchError = L"YouTube Music search timed out. Check your connection and retry.";
    state.searchInProgress = false;

    // Retry search button fits cleanly in 960x600 content and clears/refreshes search.
    EXPECT(clickPageButton(state, L"Retry search"));
    EXPECT(state.requestSearchRefresh);
    EXPECT(state.searchError.empty());

    // Keyboard Tab reaches Retry search focus target when error is shown.
    state.requestSearchRefresh = false;
    state.searchError = L"HTTP 400";
    for (int i = 0; i < 12; ++i)
        EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::Key, 0.0f, 0.0f, 0, ot::ui::ShellKey::Tab}));
    EXPECT(retainedKeyboardFocus(state));

    // Switching Search filter pill resets stale loading/error/results cleanly.
    state.requestSearchRefresh = false;
    state.searchInProgress = true;
    state.searchError = L"stale error";
    ot::ui::SearchResultRowState row;
    row.title = L"Old Song";
    state.searchResults.push_back(row);
    EXPECT(handleShellTestInput(state, {ot::ui::ShellInputKind::PointerUp, 379.0f, 142.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(state.searchFilter == ot::ui::SearchFilterMode::YouTubeSongs);
    EXPECT(!state.searchInProgress);
    EXPECT(state.searchError.empty());
    EXPECT(state.searchResults.empty());
    EXPECT(state.requestSearchRefresh);
}

void testCloudTrackPlaybackRequests() {
    // Non-local liked track click populates requestPlayTrack instead of dropping silently.
    ot::ui::ShellState liked;
    liked.windowWidth = 1280;
    liked.windowHeight = 800;
    liked.route = ot::ui::Route::LikedSongs;
    ot::ui::LikedTrackRowState row;
    row.id = "sp:cloud123";
    row.title = L"Midnight City";
    row.artist = L"M83";
    row.album = L"Hurry Up, We're Dreaming";
    row.durationMs = 243'000;
    liked.likedTracks.push_back(row);
    EXPECT(clickTrackTableRow(liked, 0));
    EXPECT(liked.requestPlayTrack.active);
    EXPECT_EQ(liked.requestPlayTrack.trackId, std::string("sp:cloud123"));
    EXPECT_EQ(liked.requestPlayTrack.title, std::wstring(L"Midnight City"));

    // Non-local Library Tracks row click populates requestPlayTrack.
    ot::ui::ShellState lib;
    lib.windowWidth = 1280;
    lib.windowHeight = 800;
    lib.route = ot::ui::Route::Library;
    lib.libraryTab = ot::ui::LibraryTab::Tracks;
    lib.libraryViewMode = ot::ui::LibraryViewMode::List;
    lib.likedTracks.push_back(row);
    EXPECT(handleShellTestInput(lib, {ot::ui::ShellInputKind::PointerUp, 360.0f, 300.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(lib.requestPlayTrack.active);
    EXPECT_EQ(lib.requestPlayTrack.trackId, std::string("sp:cloud123"));

    // Album track click (non-local) requests immediate album track playback.
    ot::ui::ShellState album;
    album.windowWidth = 1280;
    album.windowHeight = 800;
    album.route = ot::ui::Route::Album;
    ot::ui::AlbumTrackUiState track;
    track.id = "yt:dQw4w9WgXcQ";
    track.videoId = "dQw4w9WgXcQ";
    track.title = L"Never Gonna Give You Up";
    track.artist = L"Rick Astley";
    track.durationMs = 213'000;
    album.albumTracks.push_back(track);
    EXPECT(clickTrackTableRow(album, 0));
    EXPECT_EQ(album.requestPlayAlbumTrackIndex, 0);

    // Search song row body click (outside Queue button) plays immediately via requestPlayTrack.
    ot::ui::ShellState search;
    search.route = ot::ui::Route::Search;
    search.query = L"rick";
    search.searchResults.push_back({"dQw4w9WgXcQ", L"Never Gonna Give You Up", L"Rick Astley", L"3:33", 213'000, "song"});
    EXPECT(activateSearchTrack(search));
    EXPECT(search.requestPlayTrack.active);
    EXPECT_EQ(search.requestPlayTrack.videoId, std::string("dQw4w9WgXcQ"));
    EXPECT_EQ(search.requestPlayTrack.trackId, std::string("yt:dQw4w9WgXcQ"));
    EXPECT_EQ(search.requestPlayTrack.title, std::wstring(L"Never Gonna Give You Up"));

    // PlayerBar Play and Home Hero Play start playback when idle with queued or cloud history items.
    ot::ui::ShellState idleQueue;
    idleQueue.route = ot::ui::Route::Home;
    idleQueue.queueRows.push_back({"yt:abc123def45", "abc123def45", L"Queued Song", L"Queue Artist", L"", L"", L"",
                                   180'000, 0.0, true});
    EXPECT(handleShellTestInput(idleQueue, {ot::ui::ShellInputKind::PointerUp, 601.0f, 745.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(idleQueue.requestTogglePlayback);

    idleQueue.requestTogglePlayback = false;
    EXPECT(clickHero(idleQueue));
    EXPECT(idleQueue.route == ot::ui::Route::Home);
    EXPECT(idleQueue.requestTogglePlayback);

    ot::ui::ShellState idleCloudHistory;
    idleCloudHistory.route = ot::ui::Route::Home;
    idleCloudHistory.libraryHistory.push_back({L"Cloud Track", L"Cloud Artist", L"Cloud Album", "yt:xyz987uvw65"});
    EXPECT(clickHero(idleCloudHistory));
    EXPECT(idleCloudHistory.route == ot::ui::Route::Home);
    EXPECT(idleCloudHistory.requestPlayTrack.active);
    EXPECT_EQ(idleCloudHistory.requestPlayTrack.videoId, std::string("xyz987uvw65"));
}

void testReviewRegressionsRadioGridLyricsButtonAndTextFocus() {
    ot::ui::ShellState radio;
    radio.route = ot::ui::Route::Radio;
    radio.windowWidth = 1440;
    radio.windowHeight = 900;
    for (int i = 0; i < 8; ++i) {
        ot::ui::RadioStationUiState st;
        st.id = "st-" + std::to_string(i);
        st.name = L"Station " + std::to_wstring(i);
        st.streamUrl = "https://stream.example.com/" + std::to_string(i);
        radio.radioStations.push_back(std::move(st));
    }
    // A later card remains actionable after the retained ScrollView reveals its row.
    radio.requestPlayRadioIndex = -1;
    auto* lateRadioPlay = findPageControl<ot::ui::Button>(radio, [](const auto& button) {
        return button.tooltip() == L"Play station" || button.label() == L"Play station";
    }, 5);
    EXPECT(lateRadioPlay && clickRetainedRect(radio, lateRadioPlay, lateRadioPlay->rect()));
    EXPECT_EQ(radio.requestPlayRadioIndex, 5);

    // PlayerBar Lyrics icon toggles the retained fullscreen overlay cleanly.
    ot::ui::ShellState lyricsBar;
    lyricsBar.windowWidth = 1440;
    lyricsBar.windowHeight = 900;
    // playerBarLyricsRect at 1440x900 (kPlayerHeight=88): x=[1092..1124], y=[840..872].
    EXPECT(handleShellTestInput(lyricsBar, {ot::ui::ShellInputKind::PointerUp, 1108.0f, 856.0f, 0, ot::ui::ShellKey::Other}));
    EXPECT(ot::ui::shellOverlayOpen(lyricsBar, ot::ui::ShellOverlayId::LyricsFullscreen));
    EXPECT(lyricsBar.requestToggleLyricsFullscreen);

    // hasFocusedTextInput covers secondary route text fields.
    ot::ui::ShellState focused;
    EXPECT(!retainedTextInputFocused(focused));
    focused.route = ot::ui::Route::Radio;
    focused.radioSearchFocused = true;
    EXPECT(retainedTextInputFocused(focused));
    focused.route = ot::ui::Route::Playlists;
    focused.playlistImportUrlFocused = true;
    EXPECT(retainedTextInputFocused(focused));
    focused.route = ot::ui::Route::Social;
    focused.jamInviteFocused = true;
    EXPECT(retainedTextInputFocused(focused));
}

void testPageHostGeometryAndHistory() {
    using namespace ot::ui;
    frame::begin(0.0);
    const PageHostLayout desktop(1280, 800, 240, false);
    EXPECT(desktop.host.left == 240 && desktop.host.top == 40 && desktop.host.bottom == 712);
    EXPECT(desktop.content.left == 288 && desktop.content.top == 76 &&
           desktop.content.right == 1232 && desktop.content.bottom == 696);
    const PageHostLayout compact(599, 800, 0, true);
    EXPECT(compact.host.bottom == 676 && compact.content.left == 16 && compact.content.top == 56 &&
           compact.content.right == 583 && compact.content.bottom == 660);
    const PageHostLayout threshold(600, 800, 200, false);
    EXPECT(threshold.content.left == 248 && threshold.content.top == 76);
    const PageHostLayout tiny(20, 30, 0, true);
    EXPECT(tiny.content.width() >= 0 && tiny.content.height() >= 0);

    using Nav = PageScrollHistory::Navigation;
    PageScrollHistory history;
    EXPECT(!history.navigate(Route::Home, Route::Search, Nav::Push, 120));
    EXPECT(!history.navigate(Route::Search, Route::Home, Nav::Push, 240));
    EXPECT(!history.navigate(Route::Home, Route::Library, Nav::Push, 360));
    EXPECT(history.navigate(Route::Library, Route::Home, Nav::Back, 480) == 360);
    EXPECT(history.navigate(Route::Home, Route::Search, Nav::Back, 420) == 240);
    EXPECT(history.navigate(Route::Search, Route::Home, Nav::Forward, 250) == 420);
    EXPECT(!history.navigate(Route::Home, Route::Radio, Nav::Push, 430));
    EXPECT(!history.navigate(Route::Radio, Route::Library, Nav::Forward, 10));
}

void testPageHostClippingAndDeferredRestore() {
    using namespace ot::ui;
    frame::begin(100.0);
    ShellState search;
    search.route = Route::Search;
    auto* searchWindow = shellUiWindow(search);
    EXPECT(searchWindow);
    handleInput(search, {ShellInputKind::PointerDown, 340, 60});
    handleInput(search, {ShellInputKind::PointerUp, 340, 60});
    EXPECT(!search.searchFocused);
    handleInput(search, {ShellInputKind::PointerDown, 340, 92});
    handleInput(search, {ShellInputKind::PointerUp, 340, 92});
    EXPECT(search.searchFocused);

    ShellState liked;
    liked.route = Route::LikedSongs;
    auto& scroll = liked.scrolls[static_cast<std::size_t>(ScrollSurface::LikedSongs)];
    scroll.pendingRestore = 450;
    auto* window = shellUiWindow(liked);
    EXPECT(window);
    if (!window) return;
    syncShellWindow(*window, liked);
    EXPECT(scroll.pendingRestore == 450);
    for (int i = 0; i < 30; ++i)
        liked.likedTracks.push_back({std::to_string(i), L"Track", L"Artist", L"Album", L"", 180'000});
    frame::begin(116.0);
    syncShellWindow(*window, liked);
    EXPECT(scroll.pendingRestore < 0 && std::abs(scroll.offset - 450) < 0.01f);
    scroll.pendingRestore = 5000;
    EXPECT(handleInput(liked, {ShellInputKind::Wheel, 500, 300, 0, ShellKey::Other, false, -120}));
    EXPECT(scroll.pendingRestore < 0);
}

void testDockedQueuePanel() {
    using namespace ot::ui;
    frame::begin(300.0);
    EXPECT(QueuePanelLayout::docked(960, 240, true));
    EXPECT(!QueuePanelLayout::docked(959, 240, true));
    EXPECT(!QueuePanelLayout::docked(599, 0, true));
    ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 800;
    state.route = Route::Home;
    state.playbackActive = true;
    const auto closed = detail::shellPageHostRect(state);
    state.queueDrawerOpen = true;
    const QueuePanelLayout layout(1280, 800);
    EXPECT(layout.panel.width() == 320 && layout.panel.top == 40 && layout.panel.bottom == 712);
    EXPECT(detail::shellPageHostRect(state).right == closed.right - 320);
    state.windowWidth = 800;
    EXPECT(detail::shellPageHostRect(state).right == 800);
    const QueuePanelLayout compact(500, 800);
    EXPECT(compact.panel.left == 0 && compact.panel.bottom == 676);
    state.windowWidth = 1280;
    state.queueNames = {"One", "Two"};
    for (int i = 0; i < 30; ++i) {
        QueueDrawerRowState row;
        row.id = std::to_string(i);
        row.title = L"Track";
        row.current = i == 2;
        state.queueRows.push_back(row);
    }
    const auto info = detail::scrollLayoutInfo(state, ScrollSurface::Queue);
    EXPECT(info.viewport.top == layout.viewport.top && info.maxOffset > 0);
    EXPECT(info.contentHeight == 27 * QueuePanelLayout::rowHeight);
    auto* window = shellUiWindow(state);
    EXPECT(window);
    if (!window) return;
    syncShellWindow(*window, state);
    const Rect first = layout.row(0, 0), second = layout.row(1, 0);
    const Point start{first.left + 50, (first.top + first.bottom) / 2};
    const Point end{second.left + 50, (second.top + second.bottom) / 2};
    EXPECT(window->mouseDown(start));
    window->mouseMove(end);
    EXPECT(state.queueDragging);
    window->mouseUp(end);
    EXPECT(state.requestMoveQueueFrom == 3 && state.requestMoveQueueTo == 4 && !state.queueDragging);
    state.requestMoveQueueFrom = state.requestMoveQueueTo = -1;
    EXPECT(window->mouseDown(start));
    window->cancelPointerCapture();
    EXPECT(state.queueDragSource == -1 && !state.queueDragging);
    EXPECT(window->mouseDown(start));
    window->mouseUp(start);
    EXPECT(state.requestPlayQueueIndex == 3);
    EXPECT(focusRetainedAt(state, start.x, start.y));
    EXPECT(window->keyDown(VK_DOWN, false, false, true));
    EXPECT(state.requestMoveQueueFrom == 3 && state.requestMoveQueueTo == 4);
    EXPECT(window->keyDown(VK_DELETE));
    EXPECT(state.requestRemoveQueueIndex == 3);
    EXPECT(handleInput(state, {ShellInputKind::Wheel, start.x, start.y, 0, ShellKey::Other, false, -120}));
    for (int i = 1; i <= 30; ++i) {
        frame::begin(300 + i * 16.0);
        advanceScrollAnimations(state, 1.0f / 60.0f);
        syncShellWindow(*window, state);
    }
    EXPECT(state.scrolls[static_cast<std::size_t>(ScrollSurface::Queue)].offset > 0);
    const float offset = state.scrolls[static_cast<std::size_t>(ScrollSurface::Queue)].offset;
    const int visibleIndex = static_cast<int>(std::ceil(offset / QueuePanelLayout::rowHeight));
    const Rect visible = layout.row(visibleIndex, offset);
    const Point point{visible.left + 50, (visible.top + visible.bottom) / 2};
    state.requestPlayQueueIndex = -1;
    EXPECT(window->mouseDown(point));
    window->mouseUp(point);
    EXPECT(state.requestPlayQueueIndex == 3 + visibleIndex);
    EXPECT(window->mouseDown(point));
    state.windowWidth = 1100;
    syncShellWindow(*window, state);
    EXPECT(state.queueDragSource == -1 && !window->hasPointerCapture());
    const QueuePanelLayout resized(1100, 800);
    EXPECT(focusRetainedAt(state, resized.panel.right - 32, resized.panel.top + 28));
    EXPECT(window->keyDown(VK_RETURN));
    syncShellWindow(*window, state);
    EXPECT(!state.queueDrawerOpen && window->focusedWidget());
    if (auto* focus = window->focusedWidget())
        EXPECT(focus->toWindow(focus->focusRect()).top >= 712);
    state.queueDrawerOpen = true;
    state.queueRows.clear();
    const auto empty = detail::scrollLayoutInfo(state, ScrollSurface::Queue);
    EXPECT(empty.contentHeight == 0 && empty.maxOffset == 0);
}

void testResponsivePlayerBar() {
    using namespace ot::ui;
    frame::begin(200.0);
    for (float width : {320.0f, 599.0f, 600.0f, 800.0f, 959.0f}) {
        const PlayerBarLayout bar(width, 800);
        const bool compact = width < 600;
        const float top = 800 - PlayerBarLayout::height(width) - (compact ? 60 : 0);
        EXPECT(bar.seek.top >= top && bar.seek.bottom <= top + PlayerBarLayout::height(width));
        EXPECT(!bar.play.intersects(bar.next) && !bar.track.intersects(bar.play));
        if (compact) {
            EXPECT(PlayerBarLayout::height(width) == 64 && bar.volume.width() == 0 && bar.queue.width() == 0);
        } else {
            EXPECT(!bar.like.intersects(bar.seek) && !bar.shuffle.intersects(bar.track));
            EXPECT(!bar.volume.intersects(bar.cast) && !bar.cast.intersects(bar.lyrics) &&
                   !bar.lyrics.intersects(bar.queue) && !bar.queue.intersects(bar.mini));
            EXPECT(bar.volume.width() == 86 && bar.expand.right < width);
        }
    }
    ShellState state;
    state.windowWidth = 800;
    state.playbackActive = true;
    state.playbackDurationMs = 180'000;
    const auto click = [&](const Rect& r) {
        const float x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2;
        handleInput(state, {ShellInputKind::PointerDown, x, y});
        handleInput(state, {ShellInputKind::PointerUp, x, y});
    };
    const PlayerBarLayout narrow(800, 800);
    click(narrow.play);
    EXPECT(state.requestTogglePlayback);
    click(narrow.next);
    EXPECT(state.requestNextTrack);
    click(narrow.seek);
    EXPECT(state.requestSeekMs == 90'000);
    click(narrow.lyrics);
    EXPECT(shellOverlayOpen(state, ShellOverlayId::LyricsFullscreen));
    closeShellOverlay(state, ShellOverlayId::LyricsFullscreen);
    click(narrow.queue);
    EXPECT(state.queueDrawerOpen);
    state.queueDrawerOpen = false;
    click(narrow.cast);
    EXPECT(shellOverlayOpen(state, ShellOverlayId::CastPicker));
    closeShellOverlay(state, ShellOverlayId::CastPicker);
    click(narrow.mini);
    EXPECT(state.requestMiniPlayer);
    const float volumeY = (narrow.volume.top + narrow.volume.bottom) / 2;
    handleInput(state, {ShellInputKind::PointerDown, narrow.volume.right - 6, volumeY});
    handleInput(state, {ShellInputKind::PointerUp, narrow.volume.right - 6, volumeY});
    EXPECT(state.volumePercent == 100 && !state.volumeDragging);
    state.playbackIsRadio = true;
    state.requestSeekMs = -1;
    click(narrow.seek);
    EXPECT(state.requestSeekMs == -1);
    state.playbackIsRadio = false;
    syncShellWindow(*shellUiWindow(state), state);

    state.windowWidth = 1280;
    auto* window = shellUiWindow(state);
    EXPECT(window);
    if (!window) return;
    syncShellWindow(*window, state);
    EXPECT(focusRetainedAt(state, 1140, 756));
    state.windowWidth = 800;
    syncShellWindow(*window, state);
    const int before = state.volumePercent;
    EXPECT(window->keyDown(VK_RIGHT));
    EXPECT(state.volumePercent == (std::min)(100, before + 5));
    const auto volume = narrow.volume;
    EXPECT(window->mouseDown({volume.left + 45, (volume.top + volume.bottom) / 2}));
    EXPECT(state.volumeDragging && window->hasPointerCapture());
    state.windowWidth = 500;
    syncShellWindow(*window, state);
    EXPECT(!state.volumeDragging && !window->hasPointerCapture());
    const PlayerBarLayout compact(500, 800);
    state.requestTogglePlayback = false;
    click(compact.play);
    EXPECT(state.requestTogglePlayback);
    click(compact.track);
    EXPECT(state.route == Route::NowPlaying);
}

void testFullscreenNowPlayingLayoutAndOwnership() {
    using namespace ot::ui;
    for (const auto [width, height] : std::array<std::pair<float, float>, 6>{{
             {480.0f, 600.0f}, {599.0f, 700.0f}, {899.0f, 600.0f}, {900.0f, 560.0f}, {1280.0f, 800.0f}, {1920.0f, 1080.0f}}}) {
        const NowPlayingLayout l(width, height);
        EXPECT(l.wide == (width >= 900 && height - 40 >= 520));
        EXPECT(l.host.left == 0 && l.host.top == 40 && l.host.right == width && l.host.bottom == height);
        EXPECT(l.cover.width() == l.cover.height());
        EXPECT(l.cover.bottom <= l.seek.top);
        EXPECT(l.seek.bottom <= l.transport[0].top);
        EXPECT(l.transport[0].bottom <= l.tools[0].top);
        EXPECT(l.actions.back().bottom <= l.stage.top);
        EXPECT(l.stage.height() > 0);
        for (const auto& r : l.transport) {
            EXPECT(r.width() > 0 && r.height() > 0);
            EXPECT(r.left >= 0 && r.right <= width && r.bottom <= height);
        }
        for (const auto& r : l.actions) {
            EXPECT(r.width() > 0 && r.left >= 0 && r.right <= width);
            EXPECT(!r.intersects(l.stage));
        }
        const QueuePanelLayout q(width, height, true);
        EXPECT(q.panel.bottom == height && q.panel.top == 40);
    }
    ShellState state;
    state.route = Route::NowPlaying;
    state.routeBackStack = {Route::Search};
    state.playbackActive = true;
    state.playbackDurationMs = 180000;
    auto l = nowLayout(state);
    EXPECT(clickNow(state, l.transport[0]) && state.requestShuffleToggle);
    EXPECT(clickNow(state, l.transport[1]) && state.requestPreviousTrack);
    EXPECT(clickNow(state, l.transport[3]) && state.requestNextTrack);
    EXPECT(clickNow(state, l.transport[4]) && state.requestRepeatCycle);
    EXPECT(clickNow(state, l.tools[2]) && state.requestCastDiscover);
    EXPECT(shellOverlayOpen(state, ShellOverlayId::CastPicker));
    EXPECT(handleShellTestInput(state, {ShellInputKind::Key, 0, 0, 0, ShellKey::Escape}));
    EXPECT(state.route == Route::NowPlaying && !shellOverlayOpen(state, ShellOverlayId::CastPicker));
    EXPECT(clickNow(state, l.actions[0]));
    EXPECT(shellOverlayOpen(state, ShellOverlayId::LyricsFullscreen));
    state.windowWidth = 500;
    auto* window = shellUiWindow(state);
    if (window) syncShellWindow(*window, state);
    EXPECT(handleShellTestInput(state, {ShellInputKind::Key, 0, 0, 0, ShellKey::Escape}));
    EXPECT(state.route == Route::NowPlaying && !shellOverlayOpen(state, ShellOverlayId::LyricsFullscreen));
    l = nowLayout(state);
    EXPECT(clickNow(state, l.tools[1]) && state.queueDrawerOpen);
    EXPECT(handleShellTestInput(state, {ShellInputKind::Key, 0, 0, 0, ShellKey::Escape}));
    EXPECT(state.route == Route::NowPlaying && !state.queueDrawerOpen);
    EXPECT(clickNow(state, l.close));
    EXPECT(state.route == Route::Search);
    EXPECT(state.routeForwardStack.back() == Route::NowPlaying);
}

void testNowPlayingFocusAndVirtualMotion() {
    using namespace ot::ui;
    ShellState state;
    state.route = Route::NowPlaying;
    state.playbackActive = true;
    state.playbackDurationMs = 180000;
    auto* window = shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    auto l = nowLayout(state);
    EXPECT(focusRetainedAt(state, (l.transport[2].left + l.transport[2].right) * .5f,
                                (l.transport[2].top + l.transport[2].bottom) * .5f));
    state.windowWidth = 500;
    syncShellWindow(*window, state);
    EXPECT(window->focusedWidget() != nullptr && window->focusVisible());
    EXPECT(window->keyDown(VK_RETURN));
    EXPECT(state.requestTogglePlayback);
    l = nowLayout(state);
    EXPECT(window->mouseDown({(l.volume.left + l.volume.right) * .5f, (l.volume.top + l.volume.bottom) * .5f}));
    EXPECT(state.volumeDragging && window->hasPointerCapture());
    state.windowWidth = 1280;
    syncShellWindow(*window, state);
    EXPECT(!state.volumeDragging && !window->hasPointerCapture());
    frame::begin(1000);
    PageMotion motion;
    motion.start(PageNav::Push, false, frame::now());
    EXPECT(motion.incoming(frame::now()).alpha == 0);
    frame::begin(1110);
    const float middle = motion.incoming(frame::now()).alpha;
    EXPECT(middle > 0 && middle < 1);
    frame::begin(1220);
    EXPECT(!motion.running(frame::now()) && motion.incoming(frame::now()).identity());
    const bool reduced = motion::reduced();
    motion::setReduced(true);
    EXPECT(!ot::app::pagetx::enabled());
    motion::setReduced(reduced);
    frame::begin();
}

void testRetainedCollectionRoutesAndActions() {
    using namespace ot::ui;
    frame::begin(32000);
    ShellState state;
    state.windowWidth = 1280;
    state.windowHeight = 800;
    state.route = Route::Library;
    state.libraryTab = LibraryTab::Playlists;
    state.localPlaylists.push_back({"local-road", L"Road Trip", L"Local favourites", {}, L"C:\\covers\\road.jpg"});
    auto* window = shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    syncShellWindow(*window, state);
    auto* libraryFilter = findPageControl<TextBox>(state, [](const auto& box) {
        return box.tooltip() == L"collection.library-filter";
    });
    EXPECT(libraryFilter && clickRetainedRect(state, libraryFilter, libraryFilter->rect()));
    syncShellWindow(*window, state);
    EXPECT(state.libraryFilterFocused && window->focusedWidget() == libraryFilter);
    window->setFocus(nullptr);
    syncShellWindow(*window, state);
    EXPECT(!state.libraryFilterFocused);
    auto* collections = findPageControl<LibraryView>(state, [](const auto&) { return true; });
    EXPECT(collections != nullptr && collections->count() == 2);
    if (!collections) return;
    EXPECT(clickRetainedRect(state, collections, collections->cellRect(0)));
    EXPECT(state.route == Route::LikedSongs);

    LikedTrackRowState calm{"liked-calm", L"Calm Track", L"Artist A", L"Album A", L"C:\\Music\\calm.flac", 180000};
    calm.bpm = 75;
    calm.camelotKey = L"8A";
    calm.musicalKey = L"Am";
    LikedTrackRowState upbeat{"liked-upbeat", L"Upbeat Track", L"Artist B", L"Album B", {}, 210000};
    upbeat.bpm = 135;
    upbeat.camelotKey = L"5B";
    upbeat.musicalKey = L"C";
    state.likedTracks = {calm, upbeat};
    syncShellWindow(*window, state);
    auto* liked = findPageControl<TrackTable>(state, [](const auto&) { return true; });
    EXPECT(liked && liked->rowMetrics().height == 56 && liked->model().size() == 2);
    if (!liked) return;
    window->focusByKeyboard(liked);
    EXPECT(window->keyDown(VK_HOME));
    EXPECT(state.selectedTrackIds.size() == 1 && state.selectedTrackIds.front() == "liked-calm");
    EXPECT(window->keyDown(VK_DOWN, false, true));
    EXPECT(state.selectedTrackIds.size() == 2);
    syncShellWindow(*window, state);
    auto* restoredLiked = dynamic_cast<TrackTable*>(window->focusedWidget());
    EXPECT(restoredLiked && restoredLiked->model().selectionCount() == 2);
    EXPECT(activateMenuChoice(state, L"Filters", 1));
    EXPECT(state.bpmPresetFilter == BpmPresetFilter::Calm);
    syncShellWindow(*window, state);
    liked = findPageControl<TrackTable>(state, [](const auto&) { return true; });
    EXPECT(liked && liked->model().size() == 1);
    EXPECT(activateMenuChoice(state, L"Filters", 0));
    EXPECT(state.requestTrackColumnsChange && state.trackColumnsMask == (1u | 16u | 32u));
    EXPECT(activateMenuChoice(state, L"Filters", 4));
    EXPECT(state.route == Route::Library && state.selectedTrackIds.empty());

    syncShellWindow(*window, state);
    collections = findPageControl<LibraryView>(state, [](const auto&) { return true; });
    EXPECT(collections && collections->count() == 2);
    if (collections) {
        EXPECT(clickRetainedRect(state, collections, collections->cellRect(1)));
        EXPECT(state.route == Route::Playlists && state.selectedPlaylistId == "local-road");
        EXPECT(state.coverFlightArmed);
    }
    state.localPlaylists[0].tracks = {
        {"local-track-1", L"C:\\Music\\one.flac", L"First Track", L"Artist", L"Road Trip", 180000},
        {"cloud-track-2", {}, L"Second Track", L"Artist", L"Road Trip", 190000}
    };
    ++state.collectionDataRevision;
    syncShellWindow(*window, state);
    EXPECT(findPageControl<TextBox>(state, [](const auto& box) { return box.text() == L"Road Trip"; }) != nullptr);
    auto* playlistTable = findPageControl<TrackTable>(state, [](const auto&) { return true; });
    EXPECT(playlistTable && playlistTable->model().size() == 2);
    state.localPlaylists[0].tracks[1].title = L"Updated Second Track";
    ++state.collectionDataRevision;
    syncShellWindow(*window, state);
    playlistTable = findPageControl<TrackTable>(state, [](const auto&) { return true; });
    EXPECT(playlistTable && playlistTable->model().row(1) &&
           playlistTable->model().row(1)->title == L"Updated Second Track");
    if (playlistTable) {
        EXPECT(playlistTable->rowMetrics().height == 56);
        window->focusByKeyboard(playlistTable);
        EXPECT(window->keyDown(VK_RETURN));
        EXPECT(state.requestPlaybackPath == L"C:\\Music\\one.flac");
    }
    EXPECT(clickPageButton(state, L"Move Down"));
    EXPECT(state.requestMovePlaylistTrackDown);
    EXPECT(clickPageButton(state, L"Back to Playlists"));
    EXPECT(state.route == Route::Playlists && state.selectedPlaylistId.empty());
    syncShellWindow(*window, state);
    EXPECT(findPageControl<LibraryView>(state, [](const auto&) { return true; }) != nullptr);

    ShellState album;
    album.windowWidth = 1280;
    album.windowHeight = 800;
    album.route = Route::Album;
    album.albumName = L"Retained Album";
    album.albumArtist = L"An Artist";
    album.albumCover = L"C:\\covers\\album.jpg";
    album.albumTracks.push_back({"yt:one", "one", {}, L"Opening Track", L"An Artist", 202000, 1});
    auto* albumWindow = shellUiWindow(album);
    EXPECT(albumWindow != nullptr);
    if (!albumWindow) return;
    syncShellWindow(*albumWindow, album);
    auto* header = findPageControl<DetailHeader>(album, [](const auto&) { return true; });
    EXPECT(header && header->coverSlot().width() == 200);
    auto* albumTable = findPageControl<TrackTable>(album, [](const auto&) { return true; });
    EXPECT(albumTable && albumTable->rowMetrics().height == 56);
    if (header && header->actionButton(0)) {
        auto* play = header->actionButton(0);
        EXPECT(clickRetainedRect(album, play, play->rect()));
        EXPECT(album.requestPlayAlbumTrackIndex == 0);
    }
    album.albumTracks.clear();
    album.albumLoading = true;
    syncShellWindow(*albumWindow, album);
    albumTable = findPageControl<TrackTable>(album, [](const auto&) { return true; });
    EXPECT(albumTable && albumTable->model().size() == 0 && albumTable->preferredHeight(900) > 0);
    frame::begin(32016);
}

void testEveryShellRouteUsesRetainedPages() {
    using namespace ot::ui;
    constexpr std::array<Route, 25> routes{{
        Route::Home, Route::Search, Route::Library, Route::Album, Route::LocalFiles, Route::Stats,
        Route::NewReleases, Route::YearReview, Route::Artist, Route::TrackInfo, Route::SmartLists,
        Route::StationMix, Route::Radio, Route::LikedSongs, Route::Playlists, Route::Downloads,
        Route::Settings, Route::NowPlaying, Route::Equalizer, Route::ThemeStudio, Route::SyncStudio,
        Route::Podcasts, Route::Audiobooks, Route::Social, Route::Profile,
    }};
    for (const Route route : routes) EXPECT(detail::isRetainedShellPageRoute(route));
    EXPECT(!detail::isRetainedShellPageRoute(static_cast<Route>(routes.size())));

    ShellState state;
    auto* window = shellUiWindow(state);
    EXPECT(window != nullptr);
    if (!window) return;
    frame::begin(32017);
    for (const Route route : routes) {
        state.route = route;
        syncShellWindow(*window, state);
        window->runLayout();
        EXPECT(window->root() != nullptr);
        const bool hasScrollSurface = detail::scrollSurfaceForRouteImpl(state, route) != ScrollSurface::Count;
        EXPECT_EQ(hasScrollSurface, route != Route::YearReview && route != Route::NowPlaying);
    }
}

} // namespace

void testConnectScreenOnboarding() {
    ot::ui::ShellState s;
    ot::ui::initConnectScreenState(s, false, false);
    EXPECT(s.connectScreenOpen);
    EXPECT(!s.connectScreenDismissed);

    // Headless / perf / screenshot / QA runs skip onboarding.
    ot::ui::initConnectScreenState(s, false, true);
    EXPECT(!s.connectScreenOpen);

    // Already chosen skips onboarding.
    ot::ui::initConnectScreenState(s, true, false);
    EXPECT(!s.connectScreenOpen);
    EXPECT(s.connectScreenDismissed);

    // Selecting MusicBrainz switches catalog and dismisses onboarding.
    ot::ui::initConnectScreenState(s, false, false);
    EXPECT(!ot::ui::applyConnectChoice(s, "invalid"));
    EXPECT(s.connectScreenOpen);
    EXPECT(ot::ui::applyConnectChoice(s, "mb"));
    EXPECT(!s.connectScreenOpen);
    EXPECT(s.connectScreenDismissed);
    EXPECT(s.requestConnectChoice);
    EXPECT_EQ(s.connectChoice, std::string("mb"));
    EXPECT_EQ(s.openCatalog, std::string("mb"));

    // All remaining choices dismiss cleanly and map to open catalog ytm.
    for (std::string_view choice : {"ytm", "ytm-signin", "spotify", "local"}) {
        ot::ui::initConnectScreenState(s, false, false);
        s.requestConnectChoice = false;
        EXPECT(ot::ui::applyConnectChoice(s, choice));
        EXPECT(!s.connectScreenOpen);
        EXPECT(s.connectScreenDismissed);
        EXPECT(s.requestConnectChoice);
        EXPECT_EQ(s.connectChoice, std::string(choice));
        EXPECT_EQ(s.openCatalog, std::string("ytm"));
    }

    // Verify retained overlay mounts when connectScreenOpen=true and closes on choice.
    ot::ui::Window win;
    ot::ui::ShellState ws;
    ws.windowWidth = 1280;
    ws.windowHeight = 800;
    ot::ui::initConnectScreenState(ws, false, false);
    ot::ui::mountShellWindow(win, ws);
    ot::ui::syncShellWindow(win, ws);
    EXPECT(ot::ui::shellOverlayOpen(ws, ot::ui::ShellOverlayId::ConnectScreen));
    EXPECT(ot::ui::applyConnectChoice(ws, "ytm"));
    ot::ui::syncShellWindow(win, ws);
    EXPECT(!ot::ui::shellOverlayOpen(ws, ot::ui::ShellOverlayId::ConnectScreen));
}

int main() {
    testFullscreenNowPlayingLayoutAndOwnership();
    testRetainedCollectionRoutesAndActions();
    testNowPlayingFocusAndVirtualMotion();
    testEveryShellRouteUsesRetainedPages();
    testDockedQueuePanel();
    testPageHostGeometryAndHistory();
    testPageHostClippingAndDeferredRestore();
    testResponsivePlayerBar();
    testSidebarNavigation();
    testVideoSettingsAndNowPlayingControls();
    testLyricsSettingsOverlayPickerSearchAndSyncPreview();
    testPhoneRemoteSettingsAndQrModal();
    testRadioOverlaysAreWindowModals();
    testCastPodcastsAndSocialRoutes();
    testRetainedPodcastsSocialProfilePages();
    testVirtualPodcastRowsAndRevisions();
    testLibraryLikedSongsNavigation();
    testLocalPlaylistsCollectionAndEditor();
    testPlaylistListScrollSurface();
    testHomeSearchRetainedGeometryAndStates();
    testHomeLikedSongsTileOpensCollection();
    testSearchKeyboardFlow();
    testLikedSongsRowsPlayAndScroll();
    testShellKeyboardFocusAcrossRoutesAndText();
    testSearchResultArrowFocusAndVolumeKeyboardControl();
    testSearchFilterFocusSurvivesTopologyRebuild();
    testShellRetainedHostLifetime();
    testDragCaptureCancellationKeepsLastValue();
    testEqualizerKeyboardFocusGridAndGain();
    testLocalFilesRetainedBrowsingFilteringPlaybackAndFocus();
    testLocalFilesUnknownAlbumAndArtistGroupsRemainPlayable();
    testLocalFilesGroupGridCapsAndFiltersLargeLibraries();
    testLocalFilesAlbumGroupsUseAlbumArtistIdentity();
    testCompactLocalFilesAndDownloadsHeaderGeometry();
    testDownloadsRetryAndCompletedPlaybackActions();
    testDownloadKeyboardFocusRows();
    testKeyboardFocusScrollsSearchLibraryAndDownloads();
    testDownloadsKeyboardInputField();
    testRetainedTextBoxImeCommitAndCaret();
    testScrollWheelSpringAndSearchHitTesting();
    testLibraryAndDownloadsScrollTargets();
    testCoverBackdropCurveIsBoundedAndAnimated();
    testYouTubeSearchResultCanBeQueued();
    testShiftEnterQueuesFirstSearchResult();
    testLibraryRecentSortToggle();
    testLibraryAnalyticsImportControls();
    testStatsAndNewReleasesRetainedPages();
    testYearReviewSlideNavigationAndExports();
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(0), std::wstring(L""));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(999), std::wstring(L"999"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(1500), std::wstring(L"1.5K"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(450000), std::wstring(L"450K"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(1000000), std::wstring(L"1M"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(1200000), std::wstring(L"1.2M"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(75000000), std::wstring(L"75M"));
    EXPECT_EQ(ot::ui::detail::formatCompactListeners(2300000000LL), std::wstring(L"2.3B"));
    testArtistPageNavigationAndQueueAction();
    testProfileRouteLoadsAndOpensPlaylist();
    testTrackCreditsRouteFromNowPlaying();
    testRetainedArtistAndTrackInfoPages();
    testSmartListsAndStationMixInputs();
    testRetainedRadioSmartListsAndStationMixPages();
    testServicePlaylistImportInput();
    testLibraryPreferencesPersistInKnownMaps();
    testLibraryGridListAndDirectionalFocus();
    testDownloadSettingsControls();
    testDownloadsFolderSettingsControl();
    testThemeModeCycleControl();
    testSpotifyLoginSettingsControl();
    testSettingsActionRowsFitNarrowLayout();
    testSpotifyAccountSwitchRequestsNextSavedAccount();
    testPlaybackOutputSettingsControls();
    testSettingsScrollReachesLastCard();
    testProxySettingsEditorAndScrolling();
    testRemainingSettingsControlsAndStats();
    testMiniPlayerSettingsControlAndStripActions();
    testMiniPlayerPlacementSnapsAndVisibility();
    testEqualizerRouteAndControls();
    testThemeStudioPresetsAndAccentPicker();
    testSyncStudioRouteAndEditingFlow();
    testDownloadsQueueControls();
    testCompletedDownloadStartsPlayback();
    testNowPlayingAndPlayerBarControls();
    testLikeShortcutAndSixTickHeartPop();
    testWaveSeekBarHoverAndKeyboard();
    testToastUsesRetainedHostAndIdles();
    testSearchShimmerPhaseLoops();
    testHomeSupportCardAndShelves();
    testSearchCategoryPillsAiFilterAndPagination();
    testRichTrackTableColumnsSortBpmMultiSelectAndSnooze();
    testLibraryTabsAndUnifiedTrackPlayback();
    testQueueDrawerMultiQueueSmartOrderAndProvenance();
    testTitleBarLayoutAndAccountMenu();
    testResponsiveSidebar();
    testTitleBarHistoryAndPlayerBarParityControls();
    testNarrowWindowResponsiveBounds();
    testMotionTransitionsAndCoverFlights();
    testSearchBoundedErrorAndRetryAndFilterReset();
    testCloudTrackPlaybackRequests();
    testReviewRegressionsRadioGridLyricsButtonAndTextFocus();
    testConnectScreenOnboarding();
    return ottest::report("ui_shell_test");
}
