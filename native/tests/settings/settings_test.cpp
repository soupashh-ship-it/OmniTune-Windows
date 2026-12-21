// settings.json contract: defaults complete, unknown keys dropped like v0.2.1, eqGains repaired, UTF-8 BOM on write
// and tolerated on read, damaged files backed up, and a real v0.2.1 file migrating with every value intact.
#include "core/Settings.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>

using ot::core::Settings;
namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        wchar_t buf[MAX_PATH]{};
        ::GetTempPathW(MAX_PATH, buf);
        fs::path p = fs::path(buf) / ("omnitune-settings-" + std::to_string(::GetCurrentProcessId()));
        std::error_code ec;
        fs::create_directories(p, ec);
        return p;
    }();
    return dir;
}

} // namespace

int main() {
    const auto defaults = Settings::defaults();

    // Base 128 v0.2.1 keys + 2 Wave 1A + 1 Wave 2A + 9 Wave 2D + 3 Wave 3A + 1 Wave 4A + 4 parity keys = 148.
    EXPECT_EQ(defaults.size(), static_cast<size_t>(148));
    EXPECT_EQ(defaults["cornerRadius"].get<int>(), 2);
    EXPECT_EQ(defaults["seekWave"].get<bool>(), true);
    EXPECT_EQ(defaults["edgeLight"].get<bool>(), true);
    EXPECT_EQ(defaults["volume"].get<float>(), 0.7f);
    EXPECT_EQ(defaults["repeat"].get<int>(), 0);
    EXPECT_EQ(defaults["accentMode"].get<int>(), 0);
    EXPECT_EQ(defaults["fixedAccent"].get<std::string>(), std::string("#E8E8EB"));
    EXPECT_EQ(defaults["loudnessTarget"].get<int>(), -14);
    EXPECT_EQ(defaults["lyricsSources"].get<std::string>(),
              std::string("betterlyrics,apple,lrclib,spotify,kugou,-netease"));
    EXPECT_EQ(defaults["miniMode"].get<std::string>(), std::string("wide"));
    EXPECT_EQ(defaults["remotePort"].get<int>(), 48484);
    EXPECT(defaults["eqGains"].is_array() && defaults["eqGains"].size() == 10);
    const std::string defaultRegion = defaults["region"].get<std::string>();
    EXPECT(!defaultRegion.empty());
    EXPECT(defaultRegion.find('\0') == std::string::npos);
    EXPECT(defaults["window"].is_object());
    EXPECT_EQ(defaults["window"]["width"].get<int>(), 1440);

    // Migration: missing keys filled, unknown keys dropped, eqGains repaired.
    auto migrated = Settings::migrate(nlohmann::json::parse(R"({"volume": 0.25, "unknownKey": 1, "region": "US\u0000"})"));
    EXPECT_EQ(migrated["volume"].get<float>(), 0.25f);
    EXPECT_EQ(migrated["region"].get<std::string>(), std::string("US"));
    EXPECT_EQ(migrated.count("unknownKey"), static_cast<size_t>(0));
    EXPECT_EQ(migrated.size(), defaults.size());

    auto repaired = Settings::migrate(nlohmann::json::parse(R"({"eqGains": [1, 2, 3]})"));
    EXPECT_EQ(repaired["eqGains"].size(), static_cast<size_t>(10));
    EXPECT_EQ(repaired["eqGains"][0].get<int>(), 0);

    // Round trip: the file starts with a UTF-8 BOM and reloads identically.
    const fs::path roundTrip = tempDir() / "settings.json";
    Settings writer;
    writer.loadFrom(roundTrip);   // missing file -> defaults
    EXPECT(writer.saveTo(roundTrip));

    {
        std::ifstream in(roundTrip, std::ios::binary);
        unsigned char bom[3]{};
        in.read(reinterpret_cast<char*>(bom), 3);
        EXPECT(bom[0] == 0xEF && bom[1] == 0xBB && bom[2] == 0xBF);
    }

    Settings reader;
    EXPECT(reader.loadFrom(roundTrip));
    EXPECT(!reader.damaged());
    EXPECT_EQ(reader.volume(), 0.7f);
    EXPECT_EQ(reader.integer("audioCacheMb"), 1024);
    EXPECT(reader.flag("normalizeVolume"));

    // A damaged file is backed up, not crashed on, and the app falls back to defaults.
    const fs::path damaged = tempDir() / "damaged.json";
    ot::core::writeFileUtf8(damaged, "{ this is not json", false);
    Settings broken;
    EXPECT(!broken.loadFrom(damaged));
    EXPECT(broken.damaged());
    EXPECT(broken.corruptBackup().has_value());
    EXPECT_EQ(broken.volume(), 0.7f);
    EXPECT(fs::exists(*broken.corruptBackup()));

    // Real v0.2.1 data: every value the user had must survive the migration.
    const fs::path fixture = fs::path(OT_FIXTURE_DIR) / "settings-v0.2.1.json";
    Settings real;
    if (fs::exists(fixture)) {
        EXPECT(real.loadFrom(fixture));
        EXPECT(!real.damaged());
        EXPECT(std::abs(real.volume() - 0.46969697f) < 1e-6f);
        EXPECT_EQ(real.integer("sidebarMore"), 1);
        EXPECT_EQ(real.text("region"), std::string("IN"));
        EXPECT_EQ(real.raw()["window"]["width"].get<int>(), 1440);
        EXPECT_EQ(real.raw()["window"]["x"].get<int>(), 170);
        EXPECT(real.flag("firstRunCompleted"));
        EXPECT_EQ(real.raw()["lastUpdateCheck"].get<long long>(), 1796925003LL);
        EXPECT_EQ(real.raw().size(), defaults.size());
    } else {
        std::fprintf(stderr, "fixture missing: %s\n", fixture.string().c_str());
        ++ottest::failures();
    }

    return ottest::report("settings_test");
}
