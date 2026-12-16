// Stage 5 retained CommandPalette tests on a hidden Renderer and virtual frame clock (zero wall-clock sleeps).
// Covers: ST 640 metrics & grouping, TextBox caret/selection/IME/modal trap & restore, Turkish-aware fuzzy ranking,
// OT-only routes, palette-recent.json cap 8, PageUp/PageDown, Shift+Enter collection play vs song enqueue, repeat
// guard, PointerDown/Up row click & scrim close, exit fade & zero idle wakeups, 300ms debounce & worker cancellation.
#include "app/CommandPalette.h"
#include "app/Commands.h"
#include "app/Shortcuts.h"
#include "core/I18n.h"
#include "core/Util.h"
#include "gfx/Device.h"
#include "gfx/Renderer.h"
#include "gfx/Theme.h"
#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Controls.h"
#include "ui/Micro.h"
#include "ui/Shell.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "ui/Window.h"

#include <nlohmann/json.hpp>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

using namespace ot;

namespace {

int g_failures = 0;
double g_clock = 5000.0;

#define CHECK(cond)                                                                                                \
    do {                                                                                                           \
        if (cond) {                                                                                                \
            std::printf("  ok    %s\n", #cond);                                                                    \
        } else {                                                                                                   \
            std::printf("  FAIL  %s  (line %d)\n", #cond, __LINE__);                                               \
            ++g_failures;                                                                                          \
        }                                                                                                          \
    } while (0)

std::wstring envVar(const wchar_t* name) {
    wchar_t buf[512]{};
    const DWORD n = ::GetEnvironmentVariableW(name, buf, 512);
    return n > 0 && n < 512 ? std::wstring(buf, n) : std::wstring();
}

void frameStep(ui::Window& w, gfx::Renderer& r, double advanceMs = 16.0) {
    g_clock += advanceMs;
    ui::frame::begin(g_clock);
    r.beginFrame();
    w.paint(r);
    r.endFrame(false);
}

void frames(ui::Window& w, gfx::Renderer& r, int n) {
    for (int i = 0; i < n; ++i) frameStep(w, r);
}

void waitFrames(ui::Window& w, gfx::Renderer& r, double ms) {
    const double until = g_clock + ms;
    while (g_clock < until) frameStep(w, r, std::min(16.0, until - g_clock));
}

void typeText(ui::Window& w, gfx::Renderer& r, std::wstring_view text) {
    for (wchar_t ch : text) {
        w.charInput(ch);
        frameStep(w, r);
    }
}

struct Backdrop : ui::Widget {
    Backdrop() {
        box = add<ui::TextBox>(ui::TextBox::Look::Field, L"Background");
        btn = add<ui::Button>(ui::ButtonKind::Secondary, L"BG");
    }
    void layout() override {
        const auto r = rect();
        box->setRect(gfx::makeRect(20, 20, 240, 44));
        btn->setRect(gfx::makeRect(20, 80, 120, 40));
        (void)r;
    }
    void paint(ui::Canvas& c) override {
        c.fillRect(rect(), gfx::Color::rgb(0x181C24));
        paintChildren(c);
    }
    ui::TextBox* box = nullptr;
    ui::Button* btn = nullptr;
};

struct UiQueue {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<std::function<void()>> items;
    void push(std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lock(mu);
            items.push_back(std::move(fn));
        }
        cv.notify_all();
    }
    int waitAndDrain() {
        std::vector<std::function<void()>> local;
        {
            std::unique_lock<std::mutex> lock(mu);
            cv.wait(lock, [&] { return !items.empty(); });
            local.swap(items);
        }
        for (auto& fn : local) {
            if (fn) fn();
        }
        return static_cast<int>(local.size());
    }
};

void testMetricsAndGrouping(ui::Window& w, gfx::Renderer& r, ui::ShellState& state, UiQueue& uiq) {
    std::printf("metrics + grouping\n");
    app::CommandPaletteHost host;
    host.window = &w;
    host.state = &state;
    host.postToUi = [&](std::function<void()> fn) { uiq.push(std::move(fn)); };
    app::configureCommandPalette(host);

    app::openCommandPalette();
    frames(w, r, 2);
    const auto snap = app::commandPaletteSnapshotForTests();
    CHECK(snap.open);
    CHECK(std::abs(snap.panelRect.width() - 640.0f) < 0.5f);
    CHECK(std::abs((snap.queryRect.left - snap.panelRect.left) - 12.0f) < 0.5f);
    CHECK(std::abs((snap.queryRect.top - snap.panelRect.top) - 12.0f) < 0.5f);
    CHECK(std::abs(snap.queryRect.height() - 48.0f) < 0.5f);
    CHECK(std::abs(snap.footerRect.height() - 34.0f) < 0.5f);
    CHECK(std::abs((snap.footerRect.top - snap.listRect.bottom)) < 0.5f);
    CHECK(!snap.rowIsHeader.empty() && snap.rowIsHeader[0]);

    // Verify OT-only actions are present and carry live shortcut hints.
    app::commands::clearOverridesForTests();
    app::commands::run("command-palette"); // harmless no-op when no handler
    bool hasNewReleases = false, hasFriendActivity = false, hasListenTogether = false;
    std::wstring newRelHint;
    for (size_t i = 0; i < snap.rowKeys.size(); ++i) {
        if (snap.rowKeys[i] == "action:go-new-releases") {
            hasNewReleases = true;
            newRelHint = snap.rowHints[i];
        }
        if (snap.rowKeys[i] == "action:friend-activity") hasFriendActivity = true;
        if (snap.rowKeys[i] == "action:listen-together") hasListenTogether = true;
    }
    CHECK(hasNewReleases);
    CHECK(hasFriendActivity);
    CHECK(hasListenTogether);
    CHECK(newRelHint == app::commands::shortcutHint("go-new-releases"));

    w.keyDown(VK_ESCAPE);
    waitFrames(w, r, 200);
    CHECK(!app::commandPaletteOpen());
}

void testTextBoxModalFocusAndTurkishFuzzy(ui::Window& w, gfx::Renderer& r, ui::ShellState& state, UiQueue& uiq) {
    std::printf("textbox + modal trap + turkish fuzzy\n");
    state.likedTracks.clear();
    state.likedTracks.push_back(
        {"local:moon", L"Moonlight Drive", L"The Doors", L"Strange Days", L"C:\\Music\\Moonlight.mp3", 191'000});
    state.likedTracks.push_back(
        {"local:tr", L"Işıklar Sönünce", L"Şebnem", L"Gece", L"C:\\Music\\Isiklar.mp3", 210'000});
    state.localPlaylists = {{"pl1", L"Gece Sürüşü", L"", {}, L"", 0, 0}};

    auto* bg = static_cast<Backdrop*>(w.root());
    w.setFocus(bg->box);
    CHECK(w.focusedWidget() == bg->box);

    app::CommandPaletteHost host;
    host.window = &w;
    host.state = &state;
    host.postToUi = [&](std::function<void()> fn) { uiq.push(std::move(fn)); };
    app::configureCommandPalette(host);

    app::openCommandPalette();
    frames(w, r, 2);
    CHECK(w.hasModal());
    CHECK(w.focusedWidget() != bg->box);
    auto snap = app::commandPaletteSnapshotForTests();
    CHECK(snap.filterFocused);
    // Caret rect for IME placement works on the palette TextBox.
    gfx::Rect caretR{};
    CHECK(w.focusedWidget() && w.focusedWidget()->caretRect(caretR));
    CHECK(caretR.height() > 0.0f);

    // Tab stays trapped inside the modal overlay.
    w.keyDown(VK_TAB);
    frameStep(w, r);
    CHECK(app::commandPaletteSnapshotForTests().filterFocused);

    // Select all & delete via TextBox controls (Ctrl+A + '\b' character on Win32).
    typeText(w, r, L"bogus");
    CHECK(app::commandPaletteSnapshotForTests().query == L"bogus");
    w.keyDown('A', true);
    w.charInput(L'\b');
    frameStep(w, r);
    CHECK(app::commandPaletteSnapshotForTests().query.empty());

    // Turkish I/ı/İ/i folding matches "Işıklar Sönünce" when searching ASCII "isiklar".
    typeText(w, r, L"isiklar");
    snap = app::commandPaletteSnapshotForTests();
    bool matchedIsiklar = false;
    for (const auto& t : snap.rowTitles) {
        if (t == L"Işıklar Sönünce") matchedIsiklar = true;
    }
    CHECK(matchedIsiklar);

    // Ctrl+K closes cleanly when dispatched through commands::dispatchKey!
    bool ctrlKClosed = false;
    app::commands::setHandler("command-palette", [&] {
        app::toggleCommandPalette();
        ctrlKClosed = true;
        return true;
    });
    // Modal TextBox doesn't swallow Ctrl+K:
    CHECK(!w.keyDown('K', true));
    ui::KeyEvent ke{'K', true, false, false, false};
    CHECK(app::commands::dispatchKey(ke, app::commands::Scope::Main, w));
    CHECK(ctrlKClosed);
    CHECK(!app::commandPaletteOpen());
    CHECK(!w.hasModal());
    CHECK(w.hasPaintableOverlays());   // still animating 140ms fade-out
    CHECK(w.focusedWidget() == bg->box);

    waitFrames(w, r, 200);
    CHECK(!w.hasPaintableOverlays());
    CHECK(ui::Acrylic::liveBytes() == 0);
    // Clear bg->box caret blink focus so only overlays could emit wakeups: verify zero idle wakeups.
    w.setFocus(nullptr);
    frames(w, r, 1);
    const int afterIdle = w.invalidateAfterCalls();
    frames(w, r, 3);
    CHECK(w.invalidateAfterCalls() == afterIdle);

    app::commands::clearHandlers();
}

void testNavigationRepeatAndShiftEnter(ui::Window& w, gfx::Renderer& r, ui::ShellState& state, UiQueue& uiq) {
    std::printf("nav + pageup/down + shift-enter + pointer\n");
    std::vector<std::pair<std::string, bool>> trackCalls;
    std::vector<std::pair<std::string, bool>> albumCalls;
    std::vector<std::pair<std::string, bool>> playlistCalls;

    app::CommandPaletteHost host;
    host.window = &w;
    host.state = &state;
    host.postToUi = [&](std::function<void()> fn) { uiq.push(std::move(fn)); };
    host.onTrackAction = [&](const catalog::Track& t, bool enqueue) { trackCalls.emplace_back(t.name, enqueue); };
    host.onAlbumAction = [&](const std::string& id, const std::wstring&, bool play) {
        albumCalls.emplace_back(id, play);
    };
    host.onPlaylistAction = [&](const std::string& id, bool play) { playlistCalls.emplace_back(id, play); };
    app::configureCommandPalette(host);

    // 1. PageUp / PageDown + key repeat guard + Enter plays track vs Shift+Enter queues track.
    app::openCommandPalette();
    frames(w, r, 2);
    auto snap0 = app::commandPaletteSnapshotForTests();
    const int firstSel = snap0.selectedRow;
    w.keyDown(VK_NEXT);   // PageDown (+6 items, skipping headers)
    frameStep(w, r);
    const int pgDnSel = app::commandPaletteSnapshotForTests().selectedRow;
    CHECK(pgDnSel > firstSel);
    w.keyDown(VK_PRIOR);  // PageUp
    frameStep(w, r);
    CHECK(app::commandPaletteSnapshotForTests().selectedRow <= firstSel);

    // Narrow to "Moonlight" and verify Enter (repeat swallowed) vs Shift+Enter.
    typeText(w, r, L"Moonlight");
    w.keyDown(VK_RETURN, false, false, false, true);   // key repeat must NOT activate
    CHECK(trackCalls.empty());
    w.keyDown(VK_RETURN, false, true, false, false);   // Shift+Enter -> enqueue = true
    CHECK(trackCalls.size() == 1);
    CHECK(trackCalls[0].first == "Moonlight Drive" && trackCalls[0].second == true);
    waitFrames(w, r, 200);

    // Reopen, search "Moonlight", regular Enter -> enqueue = false (play).
    app::openCommandPalette(L"Moonlight");
    frames(w, r, 2);
    w.keyDown(VK_RETURN, false, false, false, false);
    CHECK(trackCalls.size() == 2);
    CHECK(trackCalls[1].first == "Moonlight Drive" && trackCalls[1].second == false);
    waitFrames(w, r, 200);

    // 2. Shift+Enter on a playlist triggers collection play (alt = true).
    app::openCommandPalette(L"Gece Sürüşü");
    frames(w, r, 2);
    snap0 = app::commandPaletteSnapshotForTests();
    CHECK(snap0.selectedRow >= 0 && snap0.rowKeys[snap0.selectedRow] == "playlist:pl1");
    w.keyDown(VK_RETURN, false, true, false, false);
    CHECK(playlistCalls.size() == 1);
    CHECK(playlistCalls[0].first == "pl1" && playlistCalls[0].second == true);
    waitFrames(w, r, 200);

    // 3. PointerDown / PointerUp on a row vs outside scrim.
    app::openCommandPalette(L"Gece Sürüşü");
    frames(w, r, 2);
    snap0 = app::commandPaletteSnapshotForTests();
    const float firstRowY = snap0.listRect.top + 30.0f + 24.0f;   // past 30px header into middle of row 0
    const float rowX = snap0.listRect.cx();
    // Click down on row, drag up into header/outside -> PointerUp must NOT activate!
    w.mouseDown({rowX, firstRowY}, ui::MouseButton::Left, 1);
    w.mouseUp({rowX, snap0.listRect.top + 10.0f}, ui::MouseButton::Left);
    CHECK(app::commandPaletteOpen());
    CHECK(playlistCalls.size() == 1);
    // PointerDown + PointerUp on same row -> activates!
    w.mouseDown({rowX, firstRowY}, ui::MouseButton::Left, 1);
    w.mouseUp({rowX, firstRowY}, ui::MouseButton::Left);
    CHECK(!app::commandPaletteOpen());
    CHECK(playlistCalls.size() == 2);
    CHECK(playlistCalls[1].second == false);
    waitFrames(w, r, 200);

    // Scrim click closes cleanly.
    app::openCommandPalette();
    frames(w, r, 2);
    w.mouseDown({5.0f, 5.0f}, ui::MouseButton::Left, 1);
    CHECK(!app::commandPaletteOpen());
    waitFrames(w, r, 200);
}

void testRecentPersistenceCap8(ui::Window& w, gfx::Renderer& r, ui::ShellState& state, UiQueue& uiq,
                               const std::filesystem::path& recentPath) {
    std::printf("recent persistence (cap 8)\n");
    std::error_code ec;
    std::filesystem::remove(recentPath, ec);

    app::CommandPaletteHost host;
    host.window = &w;
    host.state = &state;
    host.postToUi = [&](std::function<void()> fn) { uiq.push(std::move(fn)); };
    app::configureCommandPalette(host);

    const std::vector<std::wstring> picks = {
        L"Koyu tema", L"Açık tema", L"Sistem teması", L"AMOLED Dark", L"Nord Dark",
        L"Equalizer", L"Playlists", L"Podcasts", L"Sync Studio", L"Year Review",
    };
    for (const auto& q : picks) {
        app::openCommandPalette(q);
        frames(w, r, 1);
        w.keyDown(VK_RETURN);
        waitFrames(w, r, 200);
    }

    const auto content = core::readFileUtf8(recentPath);
    CHECK(content.has_value());
    if (content) {
        const auto j = nlohmann::json::parse(*content, nullptr, false);
        CHECK(j.is_array());
        CHECK(j.size() == 8);
        CHECK(j[0].value("key", "") == "route:year-review");
    }

    // Reopen empty: first group must be Group::Recent (0) with 8 items!
    app::openCommandPalette();
    frames(w, r, 2);
    const auto snap = app::commandPaletteSnapshotForTests();
    CHECK(!snap.rowGroups.empty() && snap.rowGroups[0] == 0);
    int recentItems = 0;
    for (size_t i = 0; i < snap.rowGroups.size(); ++i) {
        if (!snap.rowIsHeader[i] && snap.rowGroups[i] == 0) ++recentItems;
    }
    CHECK(recentItems == 8);
    w.keyDown(VK_ESCAPE);
    waitFrames(w, r, 200);

    // Corrupted / wrong-type entries in palette-recent.json must not throw or crash remember().
    core::writeFileUtf8(recentPath, R"([{"key":42},{"kind":"track","track":123},{"key":"action:settings"}])", false);
    app::openCommandPalette(L"Equalizer");
    frames(w, r, 1);
    w.keyDown(VK_RETURN);
    waitFrames(w, r, 200);
    const auto repaired = core::readFileUtf8(recentPath);
    CHECK(repaired.has_value());
    if (repaired) {
        const auto j = nlohmann::json::parse(*repaired, nullptr, false);
        CHECK(j.is_array() && j.size() == 2);
        CHECK(j[0].value("key", "") == "route:equalizer");
        CHECK(j[1].value("key", "") == "action:settings");
    }
}

void testDebounceCancellationAndAsyncGrouping(ui::Window& w, gfx::Renderer& r, ui::ShellState& state, UiQueue& uiq) {
    std::printf("debounce + worker cancellation + async catalog pinned last\n");
    std::mutex mu;
    std::condition_variable cv;
    int workerStarted = 0;
    bool worker1CanFinish = false;
    bool worker1Cancelled = false;
    std::vector<std::string> startedQueries;

    app::CommandPaletteHost host;
    host.window = &w;
    host.state = &state;
    host.postToUi = [&](std::function<void()> fn) { uiq.push(std::move(fn)); };
    host.catalogSearch = [&](const std::string& query, const YoutubeExplode::CancellationToken& ct) {
        int myIdx = 0;
        {
            std::lock_guard<std::mutex> lock(mu);
            myIdx = ++workerStarted;
            startedQueries.push_back(query);
            cv.notify_all();
        }
        if (myIdx == 1) {
            std::unique_lock<std::mutex> lock(mu);
            cv.wait(lock, [&] { return worker1CanFinish; });
            worker1Cancelled = ct.isCancellationRequested();
            return app::PaletteCatalogResult{};
        }
        app::PaletteCatalogResult res;
        catalog::Track tr;
        tr.id = "yt:cat1";
        tr.videoId = "cat1";
        tr.name = "Discovery Track";
        tr.artists.push_back({"a1", "Daft Punk"});
        res.tracks.push_back(tr);

        catalog::Album al;
        al.id = "alb1";
        al.name = "Discovery";
        al.artists.push_back({"a1", "Daft Punk"});
        res.albums.push_back(al);

        catalog::Artist ar;
        ar.id = "art1";
        ar.name = "Daft Punk";
        res.artists.push_back(ar);
        return res;
    };
    app::configureCommandPalette(host);

    // Ensure a local match exists for "Discovery" so we verify catalog stays LAST!
    state.likedTracks.push_back({"local:disc", L"Discovery Local Mix", L"Local Artist", L"Local", L"", 180'000});

    app::openCommandPalette();
    frames(w, r, 2);

    // < 2 chars: never schedules search even past 350 ms.
    typeText(w, r, L"d");
    waitFrames(w, r, 350);
    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK(workerStarted == 0);
    }

    // Type "i" -> "di": at +250ms, still debounced (<300ms); at +305ms -> worker #1 starts.
    w.charInput(L'i');
    frameStep(w, r);
    const int beforeCalls = w.invalidateAfterCalls();
    waitFrames(w, r, 250);
    CHECK(w.invalidateAfterCalls() > beforeCalls);
    {
        std::lock_guard<std::mutex> lock(mu);
        CHECK(workerStarted == 0);
    }
    const float listHBeforeSearch = app::commandPaletteSnapshotForTests().listRect.height();
    waitFrames(w, r, 70);
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] { return workerStarted == 1; });
        CHECK(startedQueries[0] == "di");
    }
    frameStep(w, r);
    const auto searchingSnap = app::commandPaletteSnapshotForTests();
    CHECK(searchingSnap.searching);
    CHECK(searchingSnap.listRect.height() >= listHBeforeSearch + 47.0f);

    // New keystrokes while worker #1 is in flight cancel its token immediately!
    typeText(w, r, L"scovery");
    {
        std::lock_guard<std::mutex> lock(mu);
        worker1CanFinish = true;
        cv.notify_all();
    }
    // Wait for worker #1 token cancellation flag + debounce of "discovery" (no sleeps: cv wait!).
    waitFrames(w, r, 320);
    {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] { return workerStarted == 2; });
        CHECK(worker1Cancelled);
        CHECK(startedQueries[1] == "discovery");
    }

    // Pump uiQueue until worker #2 posts its result (bounded deterministic cv check isn't needed if we signal on
    // postToUi; let's wait until uiq has worker #2's item without sleeping!).
    // Wait briefly via Spin/Condition? No — use a mutex/cv in postToUi? Or simpler: poll while calling uiq.drain()
    // ONLY isn't zero-sleep, wait: how does postToUi finish deterministically without polling?
    // Look! worker #2 finishes asynchronously on another thread! Wait until uiq has a callback via cv!
    while (app::commandPaletteSnapshotForTests().searching) {
        uiq.waitAndDrain();
        frameStep(w, r);
    }

    const auto snap = app::commandPaletteSnapshotForTests();
    CHECK(!snap.searching);
    // Verify catalog items arrived AND sit AFTER local groups (Library/Commands).
    int maxLocalGroupIdx = -1;
    int minCatalogGroupIdx = 999999;
    bool sawSong = false, sawArtist = false, sawAlbum = false;
    for (int i = 0; i < static_cast<int>(snap.rowGroups.size()); ++i) {
        const int g = snap.rowGroups[i];
        if (g == 1 || g == 2) maxLocalGroupIdx = std::max(maxLocalGroupIdx, i);
        if (g >= 3) {
            minCatalogGroupIdx = std::min(minCatalogGroupIdx, i);
            if (g == 3 && !snap.rowIsHeader[i]) sawSong = true;
            if (g == 4 && !snap.rowIsHeader[i]) sawAlbum = true;
            if (g == 5 && !snap.rowIsHeader[i]) sawArtist = true;
        }
    }
    CHECK(sawSong && sawAlbum && sawArtist);
    CHECK(maxLocalGroupIdx < minCatalogGroupIdx);

    // Test Shift+Enter on catalog album vs catalog song!
    std::string playedAlbum;
    bool albumPlayFlag = false;
    host.onAlbumAction = [&](const std::string& id, const std::wstring&, bool play) {
        playedAlbum = id;
        albumPlayFlag = play;
    };
    app::configureCommandPalette(host);
    // Select album row and press Shift+Enter.
    int stepsToAlbum = 0;
    const int curSel = snap.selectedRow;
    for (int i = curSel; i < static_cast<int>(snap.rowGroups.size()); ++i) {
        if (!snap.rowIsHeader[i]) {
            if (snap.rowGroups[i] == 4) break;
            ++stepsToAlbum;
        }
    }
    for (int s = 0; s < stepsToAlbum; ++s) w.keyDown(VK_DOWN);
    frameStep(w, r);
    const auto midSnap = app::commandPaletteSnapshotForTests();
    CHECK(midSnap.selectedRow >= 0 && midSnap.rowKeys[midSnap.selectedRow] == "album:alb1");
    w.keyDown(VK_RETURN, false, true, false, false);
    CHECK(playedAlbum == "alb1" && albumPlayFlag == true);

    waitFrames(w, r, 200);
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    ::SetConsoleOutputCP(CP_UTF8);
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    const std::wstring savedData = envVar(L"OMNITUNE_DATA_DIR");
    const std::filesystem::path tempDir =
        std::filesystem::temp_directory_path() / (L"ot-palette-test-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", tempDir.wstring().c_str());

    ::SetEnvironmentVariableW(L"OMNITUNE_ACRYLIC", L"force");
    ui::motion::setReduced(false);
    ui::motion::setSystemAnimations(true);
    ui::setUiTheme(gfx::Theme::loadEmbedded(false));

    HWND target = ::CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 1024, 720, nullptr, nullptr,
                                    ::GetModuleHandleW(nullptr), nullptr);
    if (!target) {
        std::printf("no hidden window\n");
        return 1;
    }
    gfx::Renderer renderer;
    if (!renderer.initialize(target, 1024, 720, 1.0f)) {
        std::printf("renderer initialize failed\n");
        return 1;
    }
    renderer.setInterfaceFont(L"Bricolage Grotesque");
    ui::frame::begin(g_clock);

    {
        ui::Window w;
        w.setClientRect({0, 0, 1024, 720});
        w.setDpiScale(1.0f);
        w.setRoot(std::make_unique<Backdrop>());
        frames(w, renderer, 1);

        ui::ShellState state;
        UiQueue uiq;
        testMetricsAndGrouping(w, renderer, state, uiq);
        testTextBoxModalFocusAndTurkishFuzzy(w, renderer, state, uiq);
        testNavigationRepeatAndShiftEnter(w, renderer, state, uiq);
        testRecentPersistenceCap8(w, renderer, state, uiq, tempDir / L"palette-recent.json");
        testDebounceCancellationAndAsyncGrouping(w, renderer, state, uiq);

        app::shutdownCommandPalette();
    }

    renderer.shutdown();
    ::DestroyWindow(target);
    ui::frame::begin();
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", savedData.empty() ? nullptr : savedData.c_str());
    std::filesystem::remove_all(tempDir, ec);
    if (SUCCEEDED(com)) ::CoUninitialize();

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall command_palette checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
