#include "core/PodcastStore.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using ot::core::PodcastStore;

namespace {

fs::path tempDir() {
    wchar_t buffer[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buffer);
    const fs::path directory = fs::path(buffer) / (L"omnitune-podcasts-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    ec.clear();
    fs::create_directories(directory, ec);
    EXPECT(!ec);
    return directory;
}

std::string pathUtf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

void writeJson(const fs::path& file, const Json& document) {
    fs::create_directories(file.parent_path());
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output << document.dump(2);
}

void testStateProgressDownloadsAndSavedTime() {
    const fs::path directory = tempDir();
    const fs::path file = directory / L"podcasts" / L"podcasts.json";
    const fs::path episodeFile = directory / L"episode.mp3";
    const fs::path nextEpisodeFile = directory / L"next episode.mp3";
    {
        std::ofstream output(episodeFile, std::ios::binary | std::ios::trunc);
        output << "podcast audio";
    }
    {
        std::ofstream output(nextEpisodeFile, std::ios::binary | std::ios::trunc);
        output << "next audio";
    }
    const Json episode = {
        {"id", "episode-1"}, {"showId", "feed-1"}, {"title", "First episode"}, {"durationMs", 180000},
        {"progressMs", 0}, {"completed", false}, {"localFile", nullptr},
        {"chapters", Json::array({{{"title", "Opening"}, {"startMs", 0}, {"endMs", 30000}}})},
        {"unknownEpisodeData", {{"retained", true}}}
    };
    const Json show = {
        {"id", "feed-1"}, {"feedUrl", "https://example.test/podcast.xml"}, {"name", "Test Show"},
        {"publisher", "Publisher"}, {"subscribed", true}, {"trimSilenceOverride", false},
        {"voiceBoostOverride", nullptr}, {"speedOverride", 1.25}, {"savedTimeMs", 900},
        {"episodes", Json::array({episode})}, {"unknownShowData", {{"retained", "yes"}}}
    };
    writeJson(file, {
        {"Subscriptions", Json::array({show})},
        {"Progress", {{"episode-1", {{"PosMs", 71000}, {"Completed", false}}}}},
        {"DownloadedFiles", {{"episode-1", pathUtf8(episodeFile)}}},
        {"TotalSavedTimeMs", 500},
        {"unknownRootData", {{"keep", true}}}
    });

    PodcastStore store;
    EXPECT(store.load(file));
    EXPECT(store.ready());
    EXPECT(!store.damaged());
    EXPECT_EQ(store.subscriptions().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(store.totalSavedTimeMs(), 900);
    const Json* loaded = store.findByFeedUrl("https://example.test/podcast.xml");
    EXPECT(loaded != nullptr);
    EXPECT_EQ(loaded->at("episodes").at(0).at("progressMs").get<int64_t>(), 71000);
    EXPECT_EQ(loaded->at("episodes").at(0).at("completed").get<bool>(), false);
    EXPECT_EQ(loaded->at("episodes").at(0).at("unknownEpisodeData").at("retained").get<bool>(), true);
    EXPECT(store.downloadedFile("episode-1").has_value());
    if (const auto downloaded = store.downloadedFile("episode-1")) EXPECT_EQ(*downloaded, episodeFile);

    EXPECT(store.addSavedTime("https://example.test/podcast.xml", 1000));
    EXPECT_EQ(store.totalSavedTimeMs(), 1900);
    EXPECT_EQ(store.findByFeedUrl("https://example.test/podcast.xml")->at("savedTimeMs").get<int64_t>(), 1900);
    EXPECT(store.updateProgress("episode-1", 170000, 180000));
    const auto [position, completed] = store.progress("episode-1");
    EXPECT_EQ(position, 170000);
    EXPECT(completed);
    EXPECT(PodcastStore::isPlayedAt(171000, 180000));
    EXPECT(!PodcastStore::isPlayedAt(100000, 180000));
    EXPECT(PodcastStore::isPlayedAt(60000, 90000));

    Json refreshed = *store.findByFeedUrl("https://example.test/podcast.xml");
    refreshed["name"] = "Renamed Show";
    refreshed["episodes"][0]["title"] = "Updated title";
    EXPECT(store.upsert(refreshed));
    const Json* updated = store.findByFeedUrl("https://example.test/podcast.xml");
    EXPECT_EQ(updated->at("name").get<std::string>(), std::string("Renamed Show"));
    EXPECT_EQ(updated->at("trimSilenceOverride").get<bool>(), false);
    EXPECT_EQ(updated->at("unknownShowData").at("retained").get<std::string>(), std::string("yes"));
    EXPECT(store.setDownloadedFile("episode-1", nextEpisodeFile));
    const auto nextDownloaded = store.downloadedFile("episode-1");
    EXPECT(nextDownloaded.has_value());
    if (nextDownloaded) EXPECT_EQ(*nextDownloaded, nextEpisodeFile);

    PodcastStore reloaded;
    EXPECT(reloaded.load(file));
    EXPECT_EQ(reloaded.totalSavedTimeMs(), 1900);
    EXPECT_EQ(reloaded.progress("episode-1").first, 170000);
    EXPECT(reloaded.progress("episode-1").second);
    EXPECT_EQ(reloaded.findByFeedUrl("https://example.test/podcast.xml")->at("episodes").at(0).at("localFile"),
              Json(pathUtf8(nextEpisodeFile)));
    const Json raw = Json::parse(*ot::core::readFileUtf8(file));
    EXPECT_EQ(raw.at("unknownRootData").at("keep").get<bool>(), true);
    EXPECT_EQ(raw.at("subscriptions").at(0).at("unknownShowData").at("retained").get<std::string>(),
              std::string("yes"));
    EXPECT(reloaded.clearDownloadedFile("episode-1"));
    EXPECT(!reloaded.downloadedFile("episode-1").has_value());
    EXPECT(fs::exists(nextEpisodeFile));

    const Json newShow = {{"id", "feed-2"}, {"feedUrl", "https://example.test/second.xml"},
                          {"name", "Second Show"}};
    EXPECT(reloaded.subscribe(newShow));
    EXPECT_EQ(reloaded.findByFeedUrl("https://example.test/second.xml")->at("subscribed").get<bool>(), true);
    EXPECT(!reloaded.subscribe(newShow));
    EXPECT(reloaded.unsubscribe("https://example.test/second.xml"));
    EXPECT(reloaded.findByFeedUrl("https://example.test/second.xml") == nullptr);

    std::ifstream rawFile(file, std::ios::binary);
    std::array<unsigned char, 3> bom{};
    rawFile.read(reinterpret_cast<char*>(bom.data()), static_cast<std::streamsize>(bom.size()));
    EXPECT_EQ(bom[0], static_cast<unsigned char>(0xEF));
    EXPECT_EQ(bom[1], static_cast<unsigned char>(0xBB));
    EXPECT_EQ(bom[2], static_cast<unsigned char>(0xBF));
    rawFile.close();
    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

void testLegacyListAndCorruptRecovery() {
    const fs::path directory = tempDir();
    const fs::path legacyDirectory = directory / L"legacy";
    const fs::path stateFile = legacyDirectory / L"podcasts.json";
    const fs::path subscriptionsFile = legacyDirectory / L"subscriptions.json";
    writeJson(subscriptionsFile, Json::array({{{"id", "legacy-feed"}, {"feedUrl", "https://example.test/legacy.xml"},
                                               {"name", "Legacy"}, {"episodes", Json::array()}}}));
    PodcastStore migrated;
    EXPECT(migrated.load(stateFile));
    EXPECT_EQ(migrated.subscriptions().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(migrated.findByFeedUrl("https://example.test/legacy.xml")->at("name").get<std::string>(),
              std::string("Legacy"));
    EXPECT(migrated.addSavedTime("https://example.test/legacy.xml", 250));
    EXPECT(fs::exists(stateFile));
    const Json migratedDocument = Json::parse(*ot::core::readFileUtf8(stateFile));
    EXPECT(migratedDocument.is_object());
    EXPECT(migratedDocument.contains("subscriptions"));
    EXPECT_EQ(migratedDocument.at("totalSavedTimeMs").get<int64_t>(), 250);

    const fs::path corruptFile = directory / L"corrupt" / L"podcasts.json";
    fs::create_directories(corruptFile.parent_path());
    {
        std::ofstream output(corruptFile, std::ios::binary | std::ios::trunc);
        output << "{ broken";
    }
    PodcastStore recovered;
    EXPECT(recovered.load(corruptFile));
    EXPECT(recovered.ready());
    EXPECT(recovered.damaged());
    EXPECT(recovered.subscriptions().empty());
    bool backupFound = false;
    for (const auto& item : fs::directory_iterator(corruptFile.parent_path()))
        if (item.path().filename().wstring().find(L"podcasts.json.corrupt.") == 0) backupFound = true;
    EXPECT(backupFound);

    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testStateProgressDownloadsAndSavedTime();
    testLegacyListAndCorruptRecovery();
    return ottest::report("podcasts_test");
}
