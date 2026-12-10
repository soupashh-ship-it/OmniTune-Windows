// Mirrors v0.2.1 Analytics_CsvImportAndPerSourceRemovalWork, plus the on-disk record shape read from history.json.
#include "core/HistoryStore.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>

using ot::core::HistoryStore;
namespace fs = std::filesystem;

namespace {
fs::path tempDir() {
    wchar_t buf[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buf);
    const fs::path dir = fs::path(buf) / ("omnitune-history-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}
} // namespace

int main() {
    const fs::path dir = tempDir();

    // The v0.2.1 test: a two-row last.fm CSV adds exactly two scrobbles under "lastfm-import", and removing that
    // source removes only those.
    const fs::path csv = dir / "lastfm.csv";
    {
        std::ofstream out(csv, std::ios::binary | std::ios::trunc);
        out << "artist,album,track,uts\n"
            << "Daft Punk,Discovery,One More Time,1700000100\n"
            << "Air,Moon Safari,La Femme D'Argent,1700000500\n";
    }

    HistoryStore store;
    const std::size_t before = store.importedCount("lastfm-import");
    const std::size_t added = store.importLastfmCsv(csv);
    EXPECT_EQ(added, static_cast<std::size_t>(2));
    EXPECT_EQ(store.importedCount("lastfm-import"), before + 2);
    EXPECT_EQ(store.size(), static_cast<std::size_t>(2));

    const auto first = store.entries().front();
    EXPECT_EQ(first.artistName, std::string("Daft Punk"));
    EXPECT_EQ(first.albumName, std::string("Discovery"));
    EXPECT_EQ(first.trackName, std::string("One More Time"));
    EXPECT_EQ(first.startedAtUnix, static_cast<int64_t>(1700000100));
    EXPECT_EQ(first.source, std::string("lastfm-import"));

    // A locally played entry must survive a removal scoped to the import source.
    store.append(ot::core::HistoryEntry{.trackId = "yt:abc",
                                        .trackName = "Local Play",
                                        .artistName = "Someone",
                                        .source = "omnitune"});
    store.removeImported("lastfm-import");
    EXPECT_EQ(store.importedCount("lastfm-import"), static_cast<std::size_t>(0));
    EXPECT_EQ(store.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(store.entries().front().source, std::string("omnitune"));

    // Round trip through disk keeps v0.2.1's field names and the BOM.
    const fs::path historyFile = dir / "history.json";
    EXPECT(store.save(historyFile));
    HistoryStore reloaded;
    EXPECT(reloaded.load(historyFile));
    EXPECT_EQ(reloaded.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(reloaded.entries().front().trackName, std::string("Local Play"));

    const auto raw = ot::core::readFileUtf8(historyFile);
    EXPECT(raw.has_value());
    EXPECT(raw->find("\"artistName\"") != std::string::npos);
    EXPECT(raw->find("\"startedAtUnix\"") != std::string::npos);

    // Quoted CSV fields with embedded commas must not shift columns.
    const fs::path quoted = dir / "quoted.csv";
    {
        std::ofstream out(quoted, std::ios::binary | std::ios::trunc);
        out << "artist,album,track,uts\n"
            << "\"Earth, Wind & Fire\",\"That's the Way\",\"September\",1700001000\n";
    }
    HistoryStore quotedStore;
    EXPECT_EQ(quotedStore.importLastfmCsv(quoted), static_cast<std::size_t>(1));
    EXPECT_EQ(quotedStore.entries().front().artistName, std::string("Earth, Wind & Fire"));

    std::error_code ec;
    fs::remove_all(dir, ec);
    return ottest::report("history_test");
}
