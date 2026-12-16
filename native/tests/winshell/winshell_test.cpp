#include "TestHarness.h"

#include "core/AppPaths.h"
#include "app/Shortcuts.h"
#include "core/CrashHandler.h"
#include "core/Util.h"
#include "setup/SetupRegistration.h"
#include "winshell/SongNotification.h"
#include "winshell/WinShell.h"

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path createTempDir(std::wstring_view prefix) {
    wchar_t tmp[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, tmp);
    const fs::path p = fs::path(tmp) /
                       (std::wstring(prefix) + L"_" + std::to_wstring(::GetCurrentProcessId()) + L"_" +
                        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::create_directories(p, ec);
    return p;
}

void removeSafeTemp(const fs::path& p) {
    if (p.empty()) return;
    std::error_code ec;
    const auto st = fs::symlink_status(p, ec);
    if (ec || !fs::exists(st) || fs::is_symlink(st)) return;
    fs::remove_all(p, ec);
}

void testSandboxHkcuGuardAndRegistryRoundTrip(const fs::path& sandboxDir) {
    // OMNITUNE_DATA_DIR is set to sandboxDir in wmain before this test starts.
    EXPECT(ot::core::AppPaths::isSandboxDataDir());
    EXPECT(!ot::winshell::registrationAllowed());
    EXPECT(!ot::winshell::setProcessAppId());

    // Real production HKCU registration keys must be no-ops while OMNITUNE_DATA_DIR is set.
    std::string err;
    EXPECT(ot::setup::writeUninstallRegistration(HKEY_CURRENT_USER, ot::setup::kUninstallSubKey, sandboxDir,
                                                 "0.2.1", err));
    EXPECT(ot::setup::setAutostart(HKEY_CURRENT_USER, ot::setup::kRunSubKey, true,
                                   sandboxDir / L"OmniTune.exe", err));
    EXPECT(ot::winshell::writeIdentityKey(HKEY_CURRENT_USER,
                                          std::wstring(L"Software\\Classes\\AppUserModelId\\") +
                                              ot::winshell::kAppUserModelId,
                                          L"OmniTune", {}, &err));

    // Task-scoped custom HKCU subkey still writes, reads back, and cleans up cleanly.
    const std::wstring testSubKey =
        L"Software\\OmniTune\\Test\\WinShell_" + std::to_wstring(::GetCurrentProcessId());
    ot::winshell::removeRegistryTreeIfPresent(HKEY_CURRENT_USER, testSubKey);
    const fs::path iconPng = sandboxDir / L"OmniTune.png";
    EXPECT(ot::winshell::writeIdentityKey(HKEY_CURRENT_USER, testSubKey, L"OmniTune Test", iconPng, &err));

    wchar_t readBuf[512]{};
    DWORD readBytes = sizeof(readBuf);
    EXPECT_EQ(::RegGetValueW(HKEY_CURRENT_USER, testSubKey.c_str(), L"DisplayName", RRF_RT_REG_SZ, nullptr,
                             readBuf, &readBytes),
              ERROR_SUCCESS);
    EXPECT_EQ(std::wstring(readBuf), std::wstring(L"OmniTune Test"));

    readBytes = sizeof(readBuf);
    EXPECT_EQ(::RegGetValueW(HKEY_CURRENT_USER, testSubKey.c_str(), L"IconUri", RRF_RT_REG_SZ, nullptr,
                             readBuf, &readBytes),
              ERROR_SUCCESS);
    EXPECT_EQ(std::wstring(readBuf), iconPng.wstring());

    EXPECT(ot::winshell::removeRegistryTreeIfPresent(HKEY_CURRENT_USER, testSubKey));
    readBytes = sizeof(readBuf);
    EXPECT(::RegGetValueW(HKEY_CURRENT_USER, testSubKey.c_str(), L"DisplayName", RRF_RT_REG_SZ, nullptr,
                          readBuf, &readBytes) != ERROR_SUCCESS);
}

void testCommandsAndThemeIcons(const fs::path& workDir) {
    using namespace ot::winshell;
    EXPECT(parseCommand(L"play-pause") == Command::PlayPause);
    EXPECT(parseCommand(L"NEXT") == Command::Next);
    EXPECT(parseCommand(L"Previous") == Command::Previous);
    EXPECT(parseCommand(L"mini") == Command::Mini);
    EXPECT(parseCommand(L"invalid") == Command::None);

    EXPECT(commandFromArgs(L"\"C:\\Program Files\\OmniTune\\OmniTune.exe\" --command next") == Command::Next);
    EXPECT(commandFromArgs(L"OmniTune.exe --home") == Command::None);

    const auto tasks = jumpTasks();
    EXPECT_EQ(tasks.size(), static_cast<std::size_t>(4));

    const auto darkPx = renderGlyph("play", 24, glyphColor(false));
    EXPECT_EQ(darkPx.size(), static_cast<std::size_t>(24 * 24));
    const auto lightPx = renderGlyph("prev", 16, glyphColor(true));
    EXPECT_EQ(lightPx.size(), static_cast<std::size_t>(16 * 16));

    const auto logoPx = renderAppIcon(64, 0x33AAFF);
    EXPECT_EQ(logoPx.size(), static_cast<std::size_t>(64 * 64));
    const auto png = pngFromArgb(logoPx, 64);
    EXPECT(png.size() > 32);
    EXPECT(png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');

    HICON hi = appIcon(32, 0xFF5522);
    EXPECT(hi != nullptr);
    if (hi) ::DestroyIcon(hi);
    HICON trayMono = trayMarkIcon(16, 0xFFFFFF);
    EXPECT(trayMono != nullptr);
    if (trayMono) ::DestroyIcon(trayMono);

    const fs::path darkIcons = workDir / L"jump-dark";
    const fs::path lightIcons = workDir / L"jump-light";
    EXPECT(writeJumpListIcons(false, darkIcons));
    EXPECT(writeJumpListIcons(true, lightIcons));
    EXPECT(fs::exists(darkIcons / L"play-pause-dark.ico"));
    EXPECT(fs::exists(lightIcons / L"next-light.ico"));

    std::ifstream f(darkIcons / L"play-pause-dark.ico", std::ios::binary);
    char hdr[4]{};
    f.read(hdr, 4);
    EXPECT(hdr[0] == 0 && hdr[1] == 0 && hdr[2] == 1 && hdr[3] == 0);
}

void testThumbBarAndTaskbarProgress() {
    using namespace ot::winshell;
    const auto idle = ThumbBar::describe({false, false, false});
    EXPECT(!idle[0].enabled && !idle[1].enabled && !idle[2].enabled);
    EXPECT(std::string(idle[1].glyph) == "play");

    const auto playing = ThumbBar::describe({true, true, true});
    EXPECT(playing[0].enabled && playing[1].enabled && playing[2].enabled);
    EXPECT(std::string(playing[1].glyph) == "pause");
    EXPECT(playing[1].command == Command::PlayPause);

    ProgressInput in{};
    in.enabled = true;
    in.hasTrack = true;
    in.status = PlayStatus::Playing;
    in.positionMs = 60'000;
    in.durationMs = 120'000;
    const auto p = progressFor(in);
    EXPECT(p.flag == TBPF_NORMAL);
    EXPECT_EQ(p.completed, static_cast<ULONGLONG>(500));
    EXPECT_EQ(p.total, static_cast<ULONGLONG>(1000));

    in.status = PlayStatus::Paused;
    EXPECT(progressFor(in).flag == TBPF_PAUSED);

    in.live = true;
    EXPECT(progressFor(in).flag == TBPF_NOPROGRESS);

    in.live = false;
    in.status = PlayStatus::Buffering;
    in.positionMs = 0;
    EXPECT(progressFor(in).flag == TBPF_INDETERMINATE);

    in.status = PlayStatus::Error;
    in.recentError = true;
    in.durationMs = 0;
    const auto errProg = progressFor(in);
    EXPECT(errProg.flag == TBPF_ERROR);
    EXPECT_EQ(errProg.completed, static_cast<ULONGLONG>(1000));
}

void testSongNotificationDecisionsAndXml() {
    using namespace ot::winshell::songnotify;
    Input in{};
    EXPECT(decide(in) == Verdict::Off);

    in.enabled = true;
    in.song = false;
    EXPECT(decide(in) == Verdict::NotASong);

    in.song = true;
    in.playing = false;
    EXPECT(decide(in) == Verdict::Paused);

    in.playing = true;
    in.repeat = true;
    EXPECT(decide(in) == Verdict::Repeat);

    in.repeat = false;
    in.inView = true;
    EXPECT(decide(in) == Verdict::InView);

    in.inView = false;
    in.sinceMediaControlMs = 100.0;
    EXPECT(decide(in) == Verdict::WindowsShows);

    in.sinceMediaControlMs = 1e6;
    in.guest = true;
    in.recentChanges = kStormChanges;
    EXPECT(decide(in) == Verdict::SyncStorm);

    in.guest = false;
    in.busy = true;
    EXPECT(decide(in) == Verdict::Busy);

    in.busy = false;
    EXPECT(decide(in) == Verdict::Show);

    EXPECT_EQ(xmlEscape(L"A & B <1> \"x\""), std::wstring(L"A &amp; B &lt;1&gt; &quot;x&quot;"));
    EXPECT_EQ(fileUri(fs::path(L"C:\\Users\\a #1\\cover.png")),
              std::wstring(L"file:///C:/Users/a%20%231/cover.png"));

    Content c;
    c.title = L"Midnight & Stars";
    c.artist = L"Artist One";
    c.album = L"Album";
    c.image = fs::path(L"C:\\Temp\\art 256.png");
    c.likeButton = true;
    const std::wstring xml = toastXml(c);
    EXPECT(xml.find(L"placement=\"appLogoOverride\"") != std::wstring::npos);
    EXPECT(xml.find(L"file:///C:/Temp/art%20256.png") != std::wstring::npos);
    EXPECT(xml.find(L"arguments=\"next\"") != std::wstring::npos);
    EXPECT(xml.find(L"arguments=\"like\"") != std::wstring::npos);
    EXPECT(xml.find(L"<audio silent=\"true\"/>") != std::wstring::npos);
}

void testShortcuts56ActionsAndTextGating() {
    using namespace ot::app;
    EXPECT_EQ(shortcuts::actions().size(), static_cast<std::size_t>(56));

    shortcuts::Overrides b;
    b["bogus"] = "Ctrl+Q";
    EXPECT(shortcuts::normalize(b));
    EXPECT(b.find("bogus") == b.end());

    // Space does NOT have kInText (typing in a text box keeps Space), while Ctrl+K has kInText.
    const auto* playPause = shortcuts::find("play-pause");
    const auto* palette = shortcuts::find("command-palette");
    EXPECT(playPause != nullptr && (playPause->flags & shortcuts::kInText) == 0);
    EXPECT(palette != nullptr && (palette->flags & shortcuts::kInText) != 0);
    EXPECT_EQ(shortcuts::actionFor(b, {VK_SPACE}, false), std::string("play-pause"));
    EXPECT_EQ(shortcuts::actionFor(b, {'K', true}, false), std::string("command-palette"));

    // Custom override steals P from preview -> search.
    const auto displaced = shortcuts::assign(b, "search", shortcuts::Combo{'P'}, false);
    EXPECT(!displaced.empty());
    EXPECT_EQ(displaced[0], std::string("preview"));
    EXPECT_EQ(shortcuts::actionFor(b, {'P'}, false), std::string("search"));
}

void testCrashRecoveryMarker() {
    const fs::path marker(ot::core::CrashHandler::unreportedMarkerPath());
    std::error_code ec;
    fs::create_directories(marker.parent_path(), ec);
    EXPECT(ot::core::writeFileUtf8(marker, "Native SEH crash (crash-native-test.dmp)", false));
    const auto msg = ot::core::CrashHandler::consumeUnreported();
    EXPECT(msg.has_value());
    EXPECT(msg->find("crash-native-test.dmp") != std::string::npos);
    EXPECT(!fs::exists(marker, ec));
    EXPECT(!ot::core::CrashHandler::consumeUnreported().has_value());
}

} // namespace

int main() {
    const fs::path sandboxDir = createTempDir(L"ot-winshell-test");
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", sandboxDir.wstring().c_str());

    testSandboxHkcuGuardAndRegistryRoundTrip(sandboxDir);
    testCommandsAndThemeIcons(sandboxDir);
    testThumbBarAndTaskbarProgress();
    testSongNotificationDecisionsAndXml();
    testShortcuts56ActionsAndTextGating();
    testCrashRecoveryMarker();

    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", nullptr);
    removeSafeTemp(sandboxDir);
    return ottest::report("winshell_test");
}
