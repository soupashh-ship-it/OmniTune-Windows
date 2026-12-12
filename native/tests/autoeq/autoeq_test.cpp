// AutoEq catalog parsing/search, v0.2.1 settings/store compatibility and per-device engine profiles.
#include "audio/AutoEq.h"
#include "audio/AutoEqWorker.h"
#include "audio/ParametricEq.h"
#include "core/Settings.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <nlohmann/json.hpp>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using namespace ot::audio;

constexpr std::string_view kIndex =
    "# AutoEq index fixture\n"
    "- [1MORE Aero (ANC Off)](./HypetheSonics/GRAS%20RA0045%20in-ear/1MORE%20Aero%20(ANC%20Off)) by HypetheSonics on GRAS RA0045\r\n"
    "- [1MORE ComfoBuds Mini](./DHRME/in-ear/1MORE%20ComfoBuds%20Mini) by DHRME\n"
    "- [Sennheiser HD 600](./oratory1990/over-ear/Sennheiser%20HD%20600) by oratory1990\n"
    "- [Sennheiser HD 600](./crinacle/GRAS%2043AG-7%20over-ear/Sennheiser%20HD%20600) by crinacle on GRAS 43AG-7\n"
    "- [Sennheiser HD 600](./Rtings/Bruel%20&%20Kjaer%205128%20over-ear/Sennheiser%20HD%20600) by Rtings on Bruel & Kjaer 5128\n"
    "- [Sennheiser HD 650](./oratory1990/over-ear/Sennheiser%20HD%20650) by oratory1990\n"
    "- [Apple AirPods Pro 2 [USB-C]](./crinacle/711%20in-ear/Apple%20AirPods%20Pro%202%20[USB-C]) by crinacle on 711\n"
    "- [Beyerdynamic DT 770 PRO 80 Ohm](./oratory1990/over-ear/Beyerdynamic%20DT%20770%20PRO%2080%20Ohm) by oratory1990 (Harman over-ear 2018)\n"
    "- [Sony WH-1000XM4](./oratory1990/over-ear/Sony%20WH-1000XM4) by oratory1990\n"
    "- [Kulakl\xC4\xB1k \xC3\x9Cnl\xC3\xBC](./Someone/earbud/Kulakl%C4%B1k%20%C3%9Cnl%C3%BC) by Someone\n"
    "- [Broken line without a link] by nobody\n"
    "- [Escape](./../../etc/passwd) by attacker\n"
    "* [Not a list item](./x/in-ear/y) by z\n";

uint64_t hashPath(std::string_view text) {
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
    return hash;
}

void writeText(const fs::path& path, std::string_view text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void testIndexAndSearch() {
    const auto entries = AutoEqCatalog::parseIndexMarkdown(kIndex);
    EXPECT_EQ(entries.size(), static_cast<size_t>(10));
    if (entries.size() != 10) return;
    EXPECT_EQ(entries[0].model, std::string("1MORE Aero (ANC Off)"));
    EXPECT_EQ(entries[0].source, std::string("HypetheSonics"));
    EXPECT_EQ(entries[0].rig, std::string("GRAS RA0045"));
    EXPECT_EQ(entries[0].form, std::string("in-ear"));
    EXPECT_EQ(entries[2].displayName(), std::string("Sennheiser HD 600 (oratory1990)"));
    EXPECT_EQ(entries[3].sourceDescription(), std::string("crinacle \xC2\xB7 GRAS 43AG-7"));
    EXPECT(AutoEqCatalog::profileUrl(entries[2]).ends_with(
        "/oratory1990/over-ear/Sennheiser%20HD%20600/Sennheiser%20HD%20600%20ParametricEQ.txt"));
    EXPECT(AutoEqCatalog::pageUrl(entries[3]).ends_with(
        "/results/crinacle/GRAS%2043AG-7%20over-ear/Sennheiser%20HD%20600"));
    EXPECT(AutoEqCatalog::parseIndexMarkdown("<html>404</html>").empty());

    const auto hd = AutoEqCatalog::searchIndices(entries, "hd 6");
    EXPECT_EQ(hd.size(), static_cast<size_t>(4));
    EXPECT(hd.size() == 4 && hd[0] == 2 && hd[1] == 3 && hd[2] == 4 && hd[3] == 5);
    const auto pro = AutoEqCatalog::searchIndices(entries, "pro");
    EXPECT_EQ(pro.size(), static_cast<size_t>(2));
    EXPECT(pro.size() == 2 && entries[pro[0]].model.starts_with("Apple") &&
           entries[pro[1]].model.starts_with("Beyerdynamic"));
    const auto accents = AutoEqCatalog::searchIndices(entries, "kulaklik unlu");
    EXPECT_EQ(accents.size(), static_cast<size_t>(1));
    EXPECT(accents.size() == 1 && entries[accents[0]].model == "Kulakl\xC4\xB1k \xC3\x9Cnl\xC3\xBC");
    EXPECT(AutoEqCatalog::searchIndices(entries, "").empty());
}

void testCacheAndDeviceBindings() {
    const fs::path root =
        fs::temp_directory_path() / ("OmniTune-autoeq-test-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    if (fs::exists(root, ec)) {
        EXPECT(false); // A previous test left data behind; do not remove an unchecked path.
        return;
    }
    fs::create_directories(root);
    const fs::path cache = root / L"cache" / L"autoeq";
    const fs::path profiles = root / L"autoeq";
    const fs::path store = root / L"autoeq.json";
    const fs::path index = cache / L"INDEX.md";

    std::string largeIndex = "# Cached catalog\n";
    for (int i = 0; i < 101; ++i)
        largeIndex += "- [Model " + std::to_string(i) + "](./source/in-ear/Model%20" + std::to_string(i) + ") by source\n";
    writeText(index, largeIndex);
    EXPECT(fs::exists(index));

    ot::core::Settings settings;
    EXPECT(!settings.loadFrom(root / L"settings-missing.json"));
    AutoEqCatalog catalog(cache, profiles, store, &settings);
    std::string error;
    EXPECT(catalog.ensureCatalog(false, &error)); // Fresh cached copy: no network request.
    EXPECT_EQ(catalog.catalogCount(), static_cast<size_t>(101));
    EXPECT_EQ(catalog.search("model 42", 10).size(), static_cast<size_t>(1));

    const auto entries = AutoEqCatalog::parseIndexMarkdown(kIndex);
    const auto& hd600 = entries[2];
    const auto profilePath = cache / std::format(L"{:016x}.txt", hashPath(hd600.path));
    const std::string apo =
        "Preamp: -5.0 dB\nFilter 1: ON LSC Fc 105 Hz Gain 5.0 dB Q 0.71\nFilter 2: ON PK Fc 3400 Hz Gain -2.0 dB Q 2.1\n";
    writeText(profilePath, "# Profile: " + hd600.displayName() + "\n" + apo);
    auto downloaded = catalog.downloadProfile(hd600, &error);
    EXPECT(downloaded.has_value());
    EXPECT(downloaded && downloaded->filters.size() == 2);

    EXPECT(catalog.bindProfileToDevice("{headphones}", hd600.displayName()));
    EXPECT(catalog.bindProfileToDevice("", hd600.displayName())); // The Windows-default endpoint key.
    EXPECT_EQ(catalog.boundProfileForDevice("{headphones}"), hd600.displayName());
    const auto headphoneProfile = catalog.profileForDevice("{headphones}");
    EXPECT(headphoneProfile && headphoneProfile->filters.size() == 2);
    const auto engineProfiles = catalog.engineProfiles();
    EXPECT(engineProfiles.contains(L"{headphones}"));
    EXPECT(engineProfiles.contains(L"")); // Default key maps to the empty WASAPI selection.
    EXPECT(settings.raw().at("deviceEqProfiles").at("{headphones}") == hd600.displayName());

    const auto storedText = ot::core::readFileUtf8(store);
    EXPECT(storedText.has_value());
    if (storedText) {
        const auto stored = nlohmann::json::parse(*storedText, nullptr, false);
        EXPECT(stored.is_object());
        EXPECT(stored.contains("{headphones}") && stored.at("{headphones}").is_string());
        EXPECT(!stored.contains("devices") && !stored.contains("version")); // The v0.2.1 map schema.
    }

    AutoEqCatalog reloaded(cache, profiles, store, &settings);
    EXPECT_EQ(reloaded.boundProfileForDevice("{headphones}"), hd600.displayName());
    EXPECT(reloaded.profileForDevice("").has_value());
    EXPECT(reloaded.unbindProfileFromDevice("{headphones}"));
    EXPECT(reloaded.boundProfileForDevice("{headphones}").empty());

    const fs::path source = root / L"incoming" / L"Desk Headphones.txt";
    writeText(source, "Preamp: -2 dB\nFilter 1: ON PK Fc 800 Hz Gain 2 dB Q 1.2\n");
    const auto imported = catalog.importProfileFile(source, &error);
    EXPECT(imported && *imported == "Desk Headphones");
    EXPECT(imported && catalog.bindProfileToDevice("{desk}", *imported));
    const auto customProfile = catalog.profileForDevice("{desk}");
    EXPECT(customProfile && customProfile->filters.size() == 1);
    const auto& rtings = entries[4];
    const auto rtingsPath = cache / std::format(L"{:016x}.txt", hashPath(rtings.path));
    writeText(rtingsPath, "# Profile: " + rtings.displayName() +
        "\nFilter 1: ON PK Fc 1200 Hz Gain -3 dB Q 1.5\n");
    const auto boundExact = catalog.bindCatalogEntryToDevice("{rtings}", rtings, &error);
    EXPECT(boundExact && boundExact->filters.size() == 1);
    EXPECT_EQ(catalog.boundProfileForDevice("{rtings}"), rtings.path);
    const auto rtingsProfile = catalog.profileForDevice("{rtings}");
    EXPECT(rtingsProfile && rtingsProfile->filters.size() == 1);
    EXPECT(catalog.unbindProfileFromDevice(""));

    PeqProfile curveProfile;
    curveProfile.enabled = true;
    curveProfile.filters = {{PeqType::Peaking, 1000.0f, 6.0f, 1.0f}};
    const auto curve = peqResponseCurve(curveProfile);
    EXPECT(curve.size() > 400);
    EXPECT(std::abs(curve.front().frequencyHz - 20.0) < 1e-9);
    EXPECT(std::abs(curve.back().frequencyHz - 20000.0) < 1e-9);
    EXPECT(std::abs(curve[1].frequencyHz / curve[0].frequencyHz - std::exp2(1.0 / 48.0)) < 1e-10);
    const auto center = std::min_element(curve.begin(), curve.end(), [](const auto& a, const auto& b) {
        return std::abs(a.frequencyHz - 1000.0) < std::abs(b.frequencyHz - 1000.0);
    });
    EXPECT(center != curve.end() && std::abs(center->gainDb) < 0.2); // The compensating preamp is included.

    fs::remove_all(root, ec);
    EXPECT(!fs::exists(root));
}

void testBackgroundCatalogSearchAndProfileDownload() {
    const fs::path root =
        fs::temp_directory_path() / ("OmniTune-autoeq-worker-test-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    if (fs::exists(root, ec)) {
        EXPECT(false); // Do not remove a test directory left by an earlier process.
        return;
    }
    const fs::path cache = root / L"cache" / L"autoeq";
    const fs::path profiles = root / L"autoeq";
    const fs::path store = root / L"autoeq.json";
    const fs::path index = cache / L"INDEX.md";
    std::string indexText = "# Cached catalog\n";
    for (int i = 0; i < 101; ++i)
        indexText += "- [Model " + std::to_string(i) + "](./source/in-ear/Model%20" + std::to_string(i) + ") by source\n";
    writeText(index, indexText);

    ot::core::Settings settings;
    EXPECT(!settings.loadFrom(root / L"settings-missing.json"));
    AutoEqCatalog catalog(cache, profiles, store, &settings);
    AutoEqWorker worker(catalog);
    worker.setQuery("Model 4");
    worker.setQuery("Model 42");
    AutoEqWorkerSnapshot snapshot;
    for (int attempt = 0; attempt < 500; ++attempt) {
        snapshot = worker.snapshot();
        if (!snapshot.searching) break;
        ::Sleep(10);
    }
    EXPECT(!snapshot.searching);
    EXPECT_EQ(snapshot.query, std::string("Model 42"));
    EXPECT(snapshot.error.empty());
    EXPECT_EQ(snapshot.entries.size(), static_cast<size_t>(1));
    if (snapshot.entries.size() != 1) {
        fs::remove_all(root, ec);
        EXPECT(!fs::exists(root));
        return;
    }
    const AutoEqEntry entry = snapshot.entries.front();
    const fs::path profilePath = cache / std::format(L"{:016x}.txt", hashPath(entry.path));
    writeText(profilePath, "# Profile: " + entry.displayName() +
                           "\nPreamp: -3 dB\nFilter 1: ON PK Fc 1000 Hz Gain 4 dB Q 1.2\n");

    worker.requestProfile(entry.path, "{test-headphones}");
    std::optional<AutoEqProfileResult> result;
    for (int attempt = 0; attempt < 500 && !result; ++attempt) {
        result = worker.takeProfileResult();
        if (!result) ::Sleep(10);
    }
    EXPECT(result.has_value());
    EXPECT(result && result->error.empty());
    EXPECT(result && result->deviceId == "{test-headphones}");
    EXPECT(result && result->path == entry.path);
    EXPECT(result && result->profile && result->profile->enabled && result->profile->filters.size() == 1);
    if (result && result->profile) {
        EXPECT(catalog.bindProfileToDevice(result->deviceId, result->path));
        EXPECT(catalog.engineProfiles().contains(L"{test-headphones}"));
    }

    fs::remove_all(root, ec);
    EXPECT(!fs::exists(root));
}

void testLiveCatalog() {
    const fs::path root =
        fs::temp_directory_path() / ("OmniTune-autoeq-live-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    if (fs::exists(root, ec)) {
        EXPECT(false); // Do not remove an unchecked path.
        return;
    }
    const fs::path cache = root / L"cache" / L"autoeq";
    const fs::path profiles = root / L"autoeq";
    const fs::path store = root / L"autoeq.json";
    ot::core::Settings settings;
    settings.loadFrom(root / L"settings-missing.json");
    AutoEqCatalog catalog(cache, profiles, store, &settings);
    std::string error;
    if (!catalog.ensureCatalog(true, &error)) {
        std::fprintf(stderr, "Live AutoEq index fetch failed: %s\n", error.c_str());
        EXPECT(false);
    } else {
        std::printf("Live AutoEq catalog: %zu entries\n", catalog.catalogCount());
        EXPECT(catalog.catalogCount() > 5000);
        const auto matches = catalog.search("Sennheiser HD 600", 10);
        EXPECT(!matches.empty());
        if (!matches.empty()) {
            EXPECT_EQ(matches.front().model, std::string("Sennheiser HD 600"));
            auto profile = catalog.downloadProfile(matches.front(), &error);
            EXPECT(profile.has_value());
            EXPECT(profile && !profile->filters.empty());
            auto cached = catalog.downloadProfile(matches.front(), &error);
            EXPECT(cached && profile && *cached == *profile);
        }
    }
    fs::remove_all(root, ec);
    EXPECT(!fs::exists(root));
}

} // namespace

int main(int argc, char** argv) {
    testIndexAndSearch();
    testCacheAndDeviceBindings();
    testBackgroundCatalogSearchAndProfileDownload();
    if (argc > 1 && std::string_view(argv[1]) == "live") testLiveCatalog();
    return ottest::report("autoeq");
}
