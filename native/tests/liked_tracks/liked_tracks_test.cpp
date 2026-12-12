// Local like persistence uses the v0.2.1 liked_tracks.json Track array and stable local file IDs.
#include "core/LikedTracksStore.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>

namespace fs = std::filesystem;

namespace {
fs::path tempDir() {
    wchar_t buf[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buf);
    const fs::path dir = fs::path(buf) / (L"omnitune-liked-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}
} // namespace

int main() {
    const fs::path dir = tempDir();
    const fs::path file = dir / L"liked_tracks.json";
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << R"([{"id":"local:existing12345678","videoId":"","name":"One More Time","artists":[{"id":"","name":"Daft Punk"}],"album":{"id":"","name":"Discovery","images":[]},"durationMs":320000,"addedAt":1700000000,"year":2001,"localPath":"C:\\Music\\One More Time.flac","legacyMetadata":{"source":"v0.2.1"}},{"id":"","name":"Fallback Song","artists":[{"id":"","name":"Fallback Artist"}]}])";
    }

    ot::core::LikedTracksStore store;
    EXPECT(store.load(file));
    EXPECT(store.ready());
    EXPECT_EQ(store.size(), static_cast<std::size_t>(2));
    const auto loadedTracks = store.tracks();
    EXPECT_EQ(loadedTracks.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(loadedTracks.front().title, std::string("One More Time"));
    EXPECT_EQ(loadedTracks.front().album, std::string("Discovery"));
    EXPECT_EQ(loadedTracks.front().localPath, std::string("C:\\Music\\One More Time.flac"));

    ot::core::LikedTrack existing{.id = "local:existing12345678", .title = "One More Time", .artist = "Daft Punk"};
    EXPECT(store.isLiked(existing));
    ot::core::LikedTrack fallback{.title = "Fallback Song", .artist = "Fallback Artist"};
    EXPECT(store.isLiked(fallback));
    EXPECT(!store.toggle(fallback));
    EXPECT_EQ(store.size(), static_cast<std::size_t>(1));

    ot::core::LikedTrack added{.id = "local:new123456789012", .videoId = "abc123", .title = "New Song",
                               .artist = "New Artist", .album = "New Album", .localPath = "C:\\Music\\New Song.ogg",
                               .durationMs = 181'250};
    EXPECT(store.toggle(added));
    EXPECT(store.isLiked(added));
    EXPECT(store.save(file));
    const auto contents = ot::core::readFileUtf8(file);
    EXPECT(contents.has_value());
    EXPECT(contents->find("\"videoId\": \"abc123\"") != std::string::npos);
    EXPECT(contents->find("\"addedAt\"") != std::string::npos);
    EXPECT(contents->find("\"localPath\": \"C:\\\\Music") != std::string::npos);
    EXPECT(contents->find("\"year\": 2001") != std::string::npos);
    EXPECT(contents->find("\"legacyMetadata\"") != std::string::npos);

    ot::core::LikedTracksStore reloaded;
    EXPECT(reloaded.load(file));
    EXPECT_EQ(reloaded.size(), static_cast<std::size_t>(2));
    EXPECT(reloaded.isLiked(added));
    EXPECT(!reloaded.toggle(added));
    EXPECT(reloaded.save(file));
    EXPECT_EQ(reloaded.size(), static_cast<std::size_t>(1));
    EXPECT(reloaded.isLiked(existing));
    EXPECT(!reloaded.toggle(existing));
    EXPECT(reloaded.save(file));
    EXPECT_EQ(reloaded.size(), static_cast<std::size_t>(0));

    ot::core::LikedTracksStore missing;
    EXPECT(missing.load(dir / L"missing.json"));
    EXPECT(missing.ready());
    EXPECT_EQ(missing.size(), static_cast<std::size_t>(0));

    const fs::path corruptFile = dir / L"corrupt.json";
    {
        std::ofstream out(corruptFile, std::ios::binary | std::ios::trunc);
        out << "not-json";
    }
    ot::core::LikedTracksStore corrupt;
    EXPECT(!corrupt.load(corruptFile));
    EXPECT(!corrupt.ready());
    EXPECT(!corrupt.save(corruptFile));
    EXPECT_EQ(ot::core::readFileUtf8(corruptFile).value_or(""), std::string("not-json"));

    // The ID mirrors .NET's invariant-lowercase UTF-8 SHA-256 local track identity.
    const std::string lowerId = ot::core::localTrackId(L"C:\\Music\\Song.mp3");
    const std::string upperId = ot::core::localTrackId(L"c:\\mUsIc\\sOnG.MP3");
    EXPECT(lowerId.starts_with("local:"));
    EXPECT_EQ(lowerId, upperId);
    EXPECT_EQ(lowerId, std::string("local:361d55e77f454f83"));

    std::error_code ec;
    fs::remove_all(dir, ec);
    return ottest::report("liked_tracks_test");
}
