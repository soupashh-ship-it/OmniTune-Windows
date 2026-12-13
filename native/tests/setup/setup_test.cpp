// Mirrors v0.2.1 Setup_ArgsAndVersionComparisonBehaveCorrectly and
// Setup_ZipSlipTrailingSlashGuardBlocksSiblingDirectoryEscape.
#include "core/SetupLogic.h"
#include "TestHarness.h"

#include <windows.h>

using namespace ot::core;

int main() {
    // ---- argument parsing ----
    const auto parsed = parseSetupArgs({"/S", "--lang=de", "/DESKTOP", "/LAUNCH"});
    EXPECT(parsed.ok);
    EXPECT(parsed.args.silent);
    EXPECT_EQ(parsed.args.lang, std::string("de"));
    EXPECT(parsed.args.desktop);
    EXPECT(parsed.args.launch);
    EXPECT(parsed.args.dir.empty());

    const auto bad = parseSetupArgs({"--badflag"});
    EXPECT(!bad.ok);
    EXPECT_EQ(bad.error, std::string("--badflag"));

    // /D= takes the rest of the line, quotes and spaces included.
    const auto dirArgs = parseSetupArgs({"/S", "/D=C:\\Program Files\\OmniTune"});
    EXPECT(dirArgs.ok);
    EXPECT_EQ(dirArgs.args.dir, std::string("C:\\Program Files\\OmniTune"));

    const auto uninstallWithDir = parseSetupArgs({"/UNINSTALL", "/D=C:\\x"});
    EXPECT(!uninstallWithDir.ok);

    const auto removeWithoutUninstall = parseSetupArgs({"/REMOVEDATA"});
    EXPECT(!removeWithoutUninstall.ok);
    EXPECT_EQ(removeWithoutUninstall.error, std::string("/REMOVEDATA requires /UNINSTALL"));

    const auto removeWithUninstall = parseSetupArgs({"/UNINSTALL", "/REMOVEDATA"});
    EXPECT(removeWithUninstall.ok);
    EXPECT(removeWithUninstall.args.uninstall);
    EXPECT(removeWithUninstall.args.removeData);

    const auto screenshot = parseSetupArgs({"/S", "--screenshot", "C:\\shots"});
    EXPECT(screenshot.ok);
    EXPECT_EQ(screenshot.args.screenshotDir, std::string("C:\\shots"));
    EXPECT(!parseSetupArgs({"--screenshot"}).ok);

    EXPECT(parseSetupArgs({"/?"}).args.help);
    EXPECT(parseSetupArgs({"/AUTOSTART"}).args.autostart);
    EXPECT(parseSetupArgs({"/NOSTARTMENU"}).args.noStartMenu);

    // ---- versions ----
    EXPECT(compareVersions("0.2.0", "0.1.5") > 0);
    EXPECT(compareVersions("0.1.5", "0.2.0") < 0);
    EXPECT_EQ(compareVersions("0.2.0", "0.2.0"), 0);
    EXPECT(compareVersions("0.2.10", "0.2.9") > 0);       // numeric, not lexicographic
    EXPECT_EQ(compareVersions("1.0", "1.0.0"), 0);
    EXPECT(compareVersions("1.0.0-beta", "1.0.0") < 0);
    EXPECT_EQ(normalizeVersion("v0.2.0+abc"), std::string("0.2.0"));
    EXPECT_EQ(normalizeVersion("V1.2.3"), std::string("1.2.3"));

    // ---- Zip-Slip / sibling-prefix escape ----
    wchar_t tempPath[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, tempPath);
    const fs::path root = fs::path(tempPath) / "omnitune-zs";
    const fs::path sibling = fs::path(tempPath) / "omnitune-zs-evil";

    EXPECT(isPathInside(root, root / "app" / "OmniTune.exe"));
    EXPECT(isPathInside(root, root / "assets" / "logo.svg"));
    EXPECT(isPathInside(root, root / "x"));                    // one-character leaf stays inside the trailing separator
    EXPECT(!isPathInside(root, sibling / "pwn.txt"));       // the sibling-prefix trap
    EXPECT(!isPathInside(root, root));
    EXPECT(!isPathInside(root, root.parent_path() / "other" / "x.txt"));

    return ottest::report("setup_test");
}
