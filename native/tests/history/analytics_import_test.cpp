#include "core/HistoryStore.h"
#include "TestHarness.h"

#include <windows.h>

#include <fstream>
#include <string>
#include <vector>

#ifndef OT_FIXTURES_DIR
#define OT_FIXTURES_DIR "tests/fixtures"
#endif

namespace {
namespace fs = std::filesystem;

fs::path tempDir() {
    wchar_t buffer[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, buffer);
    const fs::path dir = fs::path(buffer) / (L"omnitune-analytics-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void writeText(const fs::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}
} // namespace

int main() {
    const fs::path dir = tempDir();
    const fs::path csv = dir / "lastfm.csv";
    const fs::path tsv = dir / "listen-history.tsv";
    const fs::path jsonFile = dir / "export.json";
    const fs::path jsonl = dir / "export.jsonl";
    const fs::path listens = dir / "listenbrainz.listens";
    const fs::path ignored = dir / "ignored.xml";
    const fs::path archive = fs::path(OT_FIXTURES_DIR) / "analytics-export.zip";
    const fs::path invalidArchive = dir / "invalid.zip";

    writeText(csv, "artist,album,track,uts\nDaft Punk,Discovery,One More Time,1700000100\n"
                   "Air,Moon Safari,La Femme D'Argent,1700000500\n");
    writeText(tsv, "uts\ttrack\tartist\talbum\n1700000100\tOne More Time\tDaft Punk\tDiscovery\n"
                   "1700000800\tComputer Love\tKraftwerk\tComputer World\n");
    writeText(jsonFile, "[{\"track\":\"One More Time\",\"artist\":\"Daft Punk\",\"album\":\"Discovery\",\"uts\":1700000100},"
                        "{\"name\":\"Digital Love\",\"artist\":\"Daft Punk\",\"album\":\"Discovery\",\"date_uts\":\"1700000900\"}]");
    writeText(jsonl, "{\"track\":\"Sexy Boy\",\"artist\":{\"#text\":\"Air\"},\"album\":\"Moon Safari\",\"uts\":1700001200}\n"
                     "{\"track\":\"Missing timestamp\",\"artist\":\"Air\"}\n");
    writeText(listens, "{\"listened_at\":1700000100,\"track_metadata\":{\"track_name\":\"One More Time\",\"artist_name\":\"Daft Punk\",\"release_name\":\"Discovery\"}}\n"
                       "{\"listened_at\":1700001600,\"track_metadata\":{\"track_name\":\"Pyramid Song\",\"artist_name\":\"Radiohead\",\"release_name\":\"Amnesiac\"}}\n"
                       "{\"listened_at\":0,\"track_metadata\":{\"track_name\":\"Invalid\",\"artist_name\":\"Radiohead\"}}\n");
    writeText(ignored, "<not-an-export />");
    writeText(invalidArchive, "not a ZIP archive");

    ot::core::HistoryStore store;
    store.append(ot::core::HistoryEntry{.trackId = "local", .trackName = "Local Play", .artistName = "Someone",
                                        .source = "omnitune"});
    const std::vector<fs::path> files{csv, tsv, jsonFile, jsonl, ignored, archive, invalidArchive};
    EXPECT_EQ(store.importLastfmExportFiles(files), static_cast<std::size_t>(6));
    EXPECT_EQ(store.importedCount("lastfm-import"), static_cast<std::size_t>(6));
    EXPECT_EQ(store.size(), static_cast<std::size_t>(7));
    EXPECT_EQ(store.entries()[0].trackName, std::string("Local Play"));
    EXPECT_EQ(store.entries()[1].trackName, std::string("One More Time"));
    EXPECT_EQ(store.entries()[1].trackId, std::string("import:Daft Punk:One More Time"));
    EXPECT_EQ(store.entries()[1].playedMs, static_cast<int64_t>(210'000));
    EXPECT_EQ(store.entries()[1].source, std::string("lastfm-import"));
    EXPECT_EQ(store.entries().back().trackName, std::string("Dayvan Cowboy"));

    EXPECT_EQ(store.importLastfmExportFiles(files), static_cast<std::size_t>(0));
    EXPECT_EQ(store.importListenBrainzExportFiles({listens, archive, invalidArchive}), static_cast<std::size_t>(2));
    EXPECT_EQ(store.importedCount("listenbrainz-import"), static_cast<std::size_t>(2));
    EXPECT_EQ(store.entries().back().trackName, std::string("Moonchild"));
    EXPECT_EQ(store.importListenBrainzExportFiles({listens, archive, invalidArchive}), static_cast<std::size_t>(0));
    store.removeImported("lastfm-import");
    EXPECT_EQ(store.importedCount("lastfm-import"), static_cast<std::size_t>(0));
    EXPECT_EQ(store.size(), static_cast<std::size_t>(3));
    EXPECT_EQ(store.entries()[0].source, std::string("omnitune"));
    EXPECT_EQ(store.entries()[1].trackName, std::string("Pyramid Song"));
    EXPECT_EQ(store.entries()[1].source, std::string("listenbrainz-import"));
    EXPECT_EQ(store.entries()[2].source, std::string("listenbrainz-import"));

    ot::core::HistoryStore online;
    const std::string apiResponse =
        R"({"payload":{"listens":[{"listened_at":1700003000,"track_metadata":{"track_name":"Everything In Its Right Place","artist_name":"Radiohead","release_name":"Kid A"}}]}})";
    EXPECT_EQ(online.importListenBrainzJson(apiResponse), static_cast<std::size_t>(1));
    EXPECT_EQ(online.importedCount("listenbrainz-import"), static_cast<std::size_t>(1));
    EXPECT_EQ(online.entries().front().trackName, std::string("Everything In Its Right Place"));
    EXPECT_EQ(online.importListenBrainzJson(apiResponse), static_cast<std::size_t>(0));

    const fs::path wrappedJson = dir / "wrapped-listenbrainz.json";
    writeText(wrappedJson, apiResponse);
    ot::core::HistoryStore wrappedStore;
    EXPECT_EQ(wrappedStore.importListenBrainzExportFiles({wrappedJson}), static_cast<std::size_t>(1));

    const fs::path floatHistory = dir / "float-history.json";
    writeText(floatHistory, R"([{"trackName":"Float Play","startedAtUnix":1700003000.5,"playedMs":12000,"durationMs":180000}])");
    ot::core::HistoryStore floatStore;
    EXPECT(floatStore.load(floatHistory));
    EXPECT_EQ(floatStore.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(floatStore.entries().front().startedAtUnix, static_cast<int64_t>(1700003000));

    std::error_code ec;
    fs::remove_all(dir, ec);
    EXPECT(!ec);
    return ottest::report("analytics_import_test");
}
