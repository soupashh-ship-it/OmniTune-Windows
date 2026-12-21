#include "core/LocalPlaylistStore.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <array>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using ot::core::LocalPlaylistStore;
using ot::core::RemovedPlaylistTrack;
using Json = nlohmann::json;

namespace {

fs::path tempDir() {
    wchar_t buffer[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buffer);
    const fs::path directory = fs::path(buffer) / (L"omnitune-playlist-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    ec.clear();
    fs::create_directories(directory, ec);
    EXPECT(!ec);
    return directory;
}

Json track(std::string id, std::string name, Json images = Json::array()) {
    return {{"id", std::move(id)}, {"videoId", ""}, {"name", std::move(name)},
            {"artists", Json::array({{{"id", "artist-1"}, {"name", "Artist"}}})},
            {"album", {{"id", "album-1"}, {"name", "Album"}, {"images", std::move(images)}}},
            {"durationMs", 180000}, {"playable", true}, {"addedAt", 0},
            {"localPath", "C:\\Music\\track.flac"}, {"unknownTrackData", {{"retained", true}}}};
}

void testSchemaAndEditing() {
    const fs::path directory = tempDir();
    const fs::path file = directory / L"local_playlists.json";
    const Json cover = {{"url", "C:\\Music\\cover.jpg"}, {"width", 640}, {"height", 640}};
    const Json legacy = {
        {"id", "local:legacy123456"}, {"name", "Old playlist"}, {"description", "Original description"},
        {"images", Json::array()}, {"totalTracks", 2}, {"createdAt", 1700000000}, {"countKnown", true},
        {"ownerId", ""}, {"ownerName", ""}, {"editable", true}, {"owned", true}, {"folderId", nullptr},
        {"continuationToken", ""}, {"continuationInUrl", true},
        {"tracks", Json::array({track("track-1", "First"), track("track-2", "Second")})},
        {"legacyPlaylistData", {{"keep", "this"}}}
    };
    {
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        output << Json::array({legacy}).dump(2);
    }

    LocalPlaylistStore store;
    EXPECT(store.load(file));
    EXPECT(store.ready());
    EXPECT_EQ(store.playlists().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(store.find("local:legacy123456")->at("totalTracks").get<int>(), 2);

    EXPECT(store.updateDetails("local:legacy123456", "  Edited name  ", "  kept description  "));
    EXPECT_EQ(store.find("local:legacy123456")->at("name").get<std::string>(), std::string("Edited name"));
    EXPECT_EQ(store.find("local:legacy123456")->at("description").get<std::string>(), std::string("kept description"));
    EXPECT_EQ(store.find("local:legacy123456")->at("legacyPlaylistData").at("keep").get<std::string>(),
              std::string("this"));

    const Json third = track("track-3", "Third", Json::array({cover}));
    EXPECT(store.addTracks("local:legacy123456", {third}));
    const Json* playlist = store.find("local:legacy123456");
    EXPECT(playlist != nullptr);
    EXPECT_EQ(playlist->at("totalTracks").get<int>(), 3);
    EXPECT_EQ(playlist->at("tracks").at(2).at("unknownTrackData").at("retained").get<bool>(), true);
    EXPECT(playlist->at("tracks").at(2).at("addedAt").get<int64_t>() > 0);
    EXPECT_EQ(playlist->at("images").at(0).at("url").get<std::string>(), std::string("C:\\Music\\cover.jpg"));
    EXPECT(store.updateCover("local:legacy123456", "C:\\OmniTune\\playlist-covers\\mix.jpg", 640, 640));
    EXPECT_EQ(store.find("local:legacy123456")->at("images").at(0).at("width").get<uint32_t>(), 640u);
    EXPECT(!store.updateCover("local:legacy123456", "invalid.jpg", 9000, 640));
    EXPECT(store.updateCover("local:legacy123456", "", 0, 0));
    EXPECT(store.find("local:legacy123456")->at("images").empty());

    const auto removed = store.removeTracks("local:legacy123456", {1, 1, 50});
    EXPECT_EQ(removed.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(removed[0].index, static_cast<std::size_t>(1));
    EXPECT_EQ(store.find("local:legacy123456")->at("totalTracks").get<int>(), 2);
    EXPECT(store.reinsertTracks("local:legacy123456", removed));
    EXPECT_EQ(store.find("local:legacy123456")->at("tracks").at(1).at("id").get<std::string>(),
              std::string("track-2"));

    EXPECT(!store.reorderTracks("local:legacy123456", {0, 0, 2}));
    EXPECT(store.reorderTracks("local:legacy123456", {2, 0, 1}));
    EXPECT_EQ(store.find("local:legacy123456")->at("tracks").at(0).at("id").get<std::string>(),
              std::string("track-3"));
    const auto undoMove = store.moveTrack("local:legacy123456", 0, 2);
    EXPECT(undoMove.has_value());
    EXPECT_EQ(store.find("local:legacy123456")->at("tracks").at(0).at("id").get<std::string>(),
              std::string("track-1"));
    if (undoMove) EXPECT(store.reorderTracks("local:legacy123456", *undoMove));
    EXPECT_EQ(store.find("local:legacy123456")->at("tracks").at(0).at("id").get<std::string>(),
              std::string("track-3"));
    EXPECT(store.updateCover("local:legacy123456", "C:\\OmniTune\\playlist-covers\\mix.jpg", 640, 640));

    const auto created = store.create("New local list", {track("track-a", "A"), track("track-b", "B")});
    EXPECT(created.has_value());
    if (created) {
        EXPECT(created->starts_with("local:"));
        EXPECT_EQ(created->size(), static_cast<std::size_t>(18));
        const Json* createdPlaylist = store.find(*created);
        EXPECT(createdPlaylist != nullptr);
        EXPECT_EQ(createdPlaylist->at("editable").get<bool>(), true);
        EXPECT_EQ(createdPlaylist->at("owned").get<bool>(), true);
        EXPECT_EQ(createdPlaylist->at("countKnown").get<bool>(), true);
        EXPECT_EQ(createdPlaylist->at("totalTracks").get<int>(), 2);
        EXPECT(store.deletePlaylist(*created));
        EXPECT(store.find(*created) == nullptr);
    }

    LocalPlaylistStore reloaded;
    EXPECT(reloaded.load(file));
    EXPECT_EQ(reloaded.playlists().size(), static_cast<std::size_t>(1));
    EXPECT_EQ(reloaded.find("local:legacy123456")->at("tracks").at(0).at("id").get<std::string>(),
              std::string("track-3"));
    EXPECT_EQ(reloaded.find("local:legacy123456")->at("legacyPlaylistData").at("keep").get<std::string>(),
              std::string("this"));
    EXPECT_EQ(reloaded.find("local:legacy123456")->at("images").at(0).at("url").get<std::string>(),
              std::string("C:\\OmniTune\\playlist-covers\\mix.jpg"));
    std::ifstream raw(file, std::ios::binary);
    std::array<unsigned char, 3> bom{};
    raw.read(reinterpret_cast<char*>(bom.data()), static_cast<std::streamsize>(bom.size()));
    EXPECT_EQ(bom[0], static_cast<unsigned char>(0xEF));
    EXPECT_EQ(bom[1], static_cast<unsigned char>(0xBB));
    EXPECT_EQ(bom[2], static_cast<unsigned char>(0xBF));
    raw.close();
    std::error_code ec;
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

void testMissingAndCorruptStores() {
    const fs::path directory = tempDir();
    const fs::path missing = directory / L"missing.json";
    LocalPlaylistStore empty;
    EXPECT(empty.load(missing));
    EXPECT(empty.ready());
    EXPECT(empty.playlists().empty());
    const auto created = empty.create("Created from missing store");
    EXPECT(created.has_value());
    EXPECT(fs::exists(missing));

    const fs::path blocked = directory / L"blocked.json";
    LocalPlaylistStore blockedStore;
    EXPECT(blockedStore.load(blocked));
    EXPECT(fs::create_directory(blocked));
    EXPECT(!blockedStore.create("Must roll back"));
    EXPECT(blockedStore.playlists().empty());
    EXPECT(blockedStore.ready());

    const fs::path corrupt = directory / L"corrupt.json";
    const std::string original = "[{ broken";
    {
        std::ofstream output(corrupt, std::ios::binary | std::ios::trunc);
        output << original;
    }
    LocalPlaylistStore damaged;
    EXPECT(!damaged.load(corrupt));
    EXPECT(damaged.ready());
    EXPECT(damaged.playlists().empty());
    bool foundBackup = false;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(directory, ec)) {
        const std::wstring name = entry.path().filename().wstring();
        if (name.starts_with(L"corrupt.json.corrupt.")) {
            foundBackup = ot::core::readFileUtf8(entry.path()).value_or("") == original;
            break;
        }
    }
    EXPECT(foundBackup);
    EXPECT_EQ(ot::core::readFileUtf8(corrupt).value_or(""), original);
    EXPECT(damaged.save());
    EXPECT_EQ(ot::core::readFileUtf8(corrupt).value_or(""), "[]");
    fs::remove_all(directory, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testSchemaAndEditing();
    testMissingAndCorruptStores();
    return ottest::report("playlist_test");
}
