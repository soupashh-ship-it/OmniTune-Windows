// AppPaths parity: root resolution and the full path table must match v0.2.1 exactly, because user data is read
// from these names on first launch.
#include "core/AppPaths.h"
#include "TestHarness.h"

#include <windows.h>

using ot::core::AppPaths;
namespace fs = std::filesystem;

int main() {
    const AppPaths& p = AppPaths::get();

    // OMNITUNE_DATA_DIR wins over everything (sandboxed test runs depend on it).
    SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", L"C:\\omnitune-sandbox");
    EXPECT_EQ(AppPaths::resolveBaseDir(), fs::path(L"C:\\omnitune-sandbox"));

    SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", L"");
    const fs::path base = AppPaths::resolveBaseDir();
    EXPECT(!base.empty());
    EXPECT(base.filename() == L"OmniTune" || base.filename() == L"data");

    // The table is derived from base, never absolute.
    EXPECT_EQ(p.base, base);
    EXPECT_EQ(p.settings, base / L"settings.json");
    EXPECT_EQ(p.history, base / L"history.json");
    EXPECT_EQ(p.likedTracks, base / L"liked_tracks.json");
    EXPECT_EQ(p.queues, base / L"queues.json");
    EXPECT_EQ(p.smartLists, base / L"smart-lists.json");
    EXPECT_EQ(p.ruleSourcesIndex, base / L"rule-sources.json");
    EXPECT_EQ(p.audioCache, base / L"cache" / L"audio");
    EXPECT_EQ(p.podcastCache, base / L"cache" / L"podcasts");
    EXPECT_EQ(p.podcastsState, base / L"podcasts" / L"podcasts.json");
    EXPECT_EQ(p.scrobbleSecrets, base / L"scrobble.dat");
    EXPECT_EQ(p.proxySecrets, base / L"proxy.dat");
    EXPECT_EQ(p.lyricsTranslations, base / L"cache" / L"lyrics-translations");

    // Account ids are sanitized exactly like v0.2.1 ([A-Za-z0-9_-] kept, the rest becomes '_').
    EXPECT_EQ(AppPaths::sanitizeAccountId(L"abc-123_X"), std::wstring(L"abc-123_X"));
    EXPECT_EQ(AppPaths::sanitizeAccountId(L"a/b c:d"), std::wstring(L"a_b_c_d"));
    EXPECT_EQ(AppPaths::sanitizeAccountId(L"user@example.com"), std::wstring(L"user_example_com"));
    EXPECT_EQ(AppPaths::sanitizeAccountId(L""), std::wstring(L""));

    return ottest::report("paths_test");
}
