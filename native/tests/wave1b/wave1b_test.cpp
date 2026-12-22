#include "TestHarness.h"

#include "audio/DownloadJob.h"
#include "audio/DownloadQueue.h"
#include "core/HistoryStore.h"
#include "core/MatchOverrides.h"
#include "core/PlaylistIO.h"
#include "core/SafeZip.h"
#include "core/Settings.h"
#include "core/SpotifyExport.h"
#include "core/Util.h"

#include <miniz.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path makeTempDir(const std::wstring& tag) {
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / (L"omnitune-wave1b-" + tag + L"-" + std::to_wstring(now));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::vector<uint8_t> buildZip(const std::vector<std::pair<std::string, std::string>>& entries) {
    mz_zip_archive zip{};
    mz_zip_writer_init_heap(&zip, 0, 0);
    for (const auto& [name, content] : entries) {
        mz_zip_writer_add_mem(&zip, name.c_str(), content.data(), content.size(),
                              static_cast<mz_uint>(MZ_DEFAULT_COMPRESSION));
    }
    void* buf = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &buf, &size);
    std::vector<uint8_t> out(static_cast<uint8_t*>(buf), static_cast<uint8_t*>(buf) + size);
    mz_free(buf);
    mz_zip_writer_end(&zip);
    return out;
}

void testMatchOverrides() {
    using namespace ot::core;
    EXPECT(isValidYouTubeVideoId("dQw4w9WgXcQ"));
    EXPECT(!isValidYouTubeVideoId("short"));
    EXPECT(!isValidYouTubeVideoId("dQw4w9WgXc!"));
    EXPECT(parseYouTubeVideoId("dQw4w9WgXcQ") == "dQw4w9WgXcQ");
    EXPECT(parseYouTubeVideoId("https://www.youtube.com/watch?v=dX3k_QDnzHE&list=PL123") == "dX3k_QDnzHE");
    EXPECT(parseYouTubeVideoId("https://music.youtube.com/watch?v=EDwb9jOVRtU") == "EDwb9jOVRtU");
    EXPECT(parseYouTubeVideoId("https://youtu.be/9aZFcosBTaQ?t=30") == "9aZFcosBTaQ");
    EXPECT(parseYouTubeVideoId("https://www.youtube.com/shorts/9aZFcosBTaQ") == "9aZFcosBTaQ");
    EXPECT(parseYouTubeVideoId("https://www.youtube.com/embed/9aZFcosBTaQ") == "9aZFcosBTaQ");

    // Hostile URL rejections
    EXPECT(!parseYouTubeVideoId("http://www.youtube.com/watch?v=dX3k_QDnzHE").has_value());
    EXPECT(!parseYouTubeVideoId("https://youtube.com.evil.com/watch?v=dX3k_QDnzHE").has_value());
    EXPECT(!parseYouTubeVideoId("https://evil@www.youtube.com/watch?v=dX3k_QDnzHE").has_value());
    EXPECT(!parseYouTubeVideoId("https://www.youtube.com:8443/watch?v=dX3k_QDnzHE").has_value());
    EXPECT(!parseYouTubeVideoId("javascript:alert(1)").has_value());
    EXPECT(!parseYouTubeVideoId("file:///C:/Windows/win.ini").has_value());

    const fs::path dir = makeTempDir(L"match");
    const fs::path file = dir / L"matches.json";
    MatchOverrideStore store;
    store.pin({matchOverrideKey("spotify:track:1", "Midnight City", "M83"), "dX3k_QDnzHE", "Midnight City", "M83", 243000, 1234});
    EXPECT(store.save(file));

    MatchOverrideStore loaded;
    EXPECT(loaded.load(file));
    const auto hit = loaded.lookupTrack("spotify:track:1", "Midnight City", "M83");
    EXPECT(hit.has_value());
    EXPECT(hit && hit->videoId == "dX3k_QDnzHE");
    EXPECT(loaded.unpin(matchOverrideKey("spotify:track:1", "", "")));
    EXPECT(!loaded.lookupTrack("spotify:track:1", "Midnight City", "M83").has_value());
    std::error_code ec;
    fs::remove_all(dir, ec);
}

void testSafeZip() {
    using namespace ot::core;
    EXPECT(isSafeZipEntryPath("Spotify Account Data/YourLibrary.json"));
    EXPECT(!isSafeZipEntryPath("../evil.json"));
    EXPECT(!isSafeZipEntryPath("a/../../evil.json"));
    EXPECT(!isSafeZipEntryPath("/etc/passwd"));
    EXPECT(!isSafeZipEntryPath("\\Windows\\System32\\cmd.exe"));
    EXPECT(!isSafeZipEntryPath("C:/Windows/win.ini"));
    EXPECT(!isSafeZipEntryPath("file.json:ads"));
    EXPECT(!isSafeZipEntryPath(std::string_view("bad\x07name.json", 13)));
    EXPECT(!isSafeZipEntryPath("./foo.json"));
    EXPECT(!isSafeZipEntryPath("a/./b.json"));
    EXPECT(!isSafeZipEntryPath("CON"));
    EXPECT(!isSafeZipEntryPath("NUL.json"));
    EXPECT(!isSafeZipEntryPath("com1.txt"));
    EXPECT(!isSafeZipEntryPath("LPT9/a.json"));
    EXPECT(!isSafeZipEntryPath("foo."));
    EXPECT(!isSafeZipEntryPath("foo "));
    EXPECT(!isSafeZipEntryPath("a//b.json"));
    EXPECT(!isSafeZipEntryPath("a<b.json"));
    EXPECT(!isSafeZipEntryPath(std::string(511, 'a')));

    const auto zip = buildZip({
        {"good/a.json", R"({"ok":true})"},
        {"../escape.json", R"({"evil":true})"},
        {"big.json", std::string(4096, 'x')},
        {"NUL.json", R"({"dev":true})"},
        {"symlink.json", R"({"link":true})"},
    });
    // Patch central-directory external_attr of "symlink.json" to Unix S_IFLNK (0120777).
    std::vector<uint8_t> patchedZip = zip;
    const std::string targetName = "symlink.json";
    for (size_t i = 0; i + 4 <= patchedZip.size(); ++i) {
        if (patchedZip[i] == 0x50 && patchedZip[i + 1] == 0x4B &&
            patchedZip[i + 2] == 0x01 && patchedZip[i + 3] == 0x02 && i + 46 + targetName.size() <= patchedZip.size()) {
            const uint16_t nameLen = static_cast<uint16_t>(patchedZip[i + 28] | (patchedZip[i + 29] << 8));
            if (nameLen == targetName.size() &&
                std::string_view(reinterpret_cast<const char*>(&patchedZip[i + 46]), nameLen) == targetName) {
                const uint32_t extAttr = 0120777u << 16;
                patchedZip[i + 38] = static_cast<uint8_t>(extAttr & 0xFF);
                patchedZip[i + 39] = static_cast<uint8_t>((extAttr >> 8) & 0xFF);
                patchedZip[i + 40] = static_cast<uint8_t>((extAttr >> 16) & 0xFF);
                patchedZip[i + 41] = static_cast<uint8_t>((extAttr >> 24) & 0xFF);
            }
        }
    }

    SafeZipLimits limits;
    limits.maxEntryBytes = 512;
    std::vector<std::string> seen;
    const auto stats = visitSafeZipBuffer(
        patchedZip.data(), patchedZip.size(),
        [](std::string_view) { return true; },
        [&](std::string_view name, std::string) { seen.emplace_back(name); },
        limits);
    EXPECT(!stats.openFailed);
    EXPECT(seen.size() == 1 && seen[0] == "good/a.json");
    EXPECT(stats.rejectedPaths == 3);
    EXPECT(stats.rejectedOversized == 1);
}

void testSpotifyExport() {
    using namespace ot::core::spotify_export;
    const auto local = parseLocalSongUri("spotify:local:Daft+Punk:Discovery:One+More+Time:320");
    EXPECT(local.has_value());
    EXPECT(local && local->artist == "Daft Punk" && local->title == "One More Time" && local->durationMs == 320000);

    const std::string yourLib = R"({
        "tracks":[{"artist":"M83","album":"HUWD","track":"Midnight City","uri":"spotify:track:111"}],
        "albums":[{"artist":"M83","album":"HUWD","uri":"spotify:album:222"}],
        "artists":[{"name":"M83","uri":"spotify:artist:333"}]
    })";
    const std::string playlistJson = R"({"playlists":[{
        "name":"Night Drive","description":"Synth classics",
        "items":[
            {"track":{"trackName":"Midnight City","artistName":"M83","albumName":"HUWD","trackUri":"spotify:track:111"}},
            {"localTrack":{"uri":"spotify:local:M83:Singles:Outro+Demo:180"}},
            {"episode":{"episodeName":"Skip me"}}
        ]
    }]})";
    const std::string followJson = R"({"userFollows":["John Coltrane","M83"]})";

    const auto zip = buildZip({
        {"Spotify Account Data/YourLibrary.json", yourLib},
        {"Spotify Account Data/Playlist1.json", playlistJson},
        {"Spotify Account Data/Follow.json", followJson},
        {"../evil/Playlist9.json", R"({"playlists":[{"name":"Evil","items":[]}]})"},
    });

    const Library lib = readZipBuffer(zip.data(), zip.size());
    EXPECT(lib.ok);
    EXPECT(lib.rejectedZipPaths == 1);
    EXPECT(lib.liked.size() == 1);
    EXPECT(lib.playlists.size() == 1);
    EXPECT(lib.playlists[0].name == "Night Drive");
    EXPECT(lib.playlists[0].description == "Synth classics");
    EXPECT(lib.playlists[0].songs.size() == 2);
    EXPECT(lib.playlists[0].skipped == 1);
    EXPECT(lib.artists.size() == 2); // M83 deduped + John Coltrane

    std::vector<size_t> likedIdx;
    std::vector<std::vector<size_t>> plIdx;
    const auto distinct = distinctSongs(lib, likedIdx, plIdx);
    EXPECT(distinct.size() == 2); // Midnight City deduped across liked + playlist
}

void testSpotifyHistoryImport() {
    ot::core::HistoryStore store;
    const std::string extended = R"([
        {"ts":"2025-01-15T20:30:00Z","ms_played":215000,"master_metadata_track_name":"Midnight City",
         "master_metadata_album_artist_name":"M83","master_metadata_album_album_name":"HUWD",
         "spotify_track_uri":"spotify:track:111"},
        {"ts":"2025-01-15T20:35:00Z","ms_played":180000,"episode_name":"Podcast Skip"}
    ])";
    const std::string account = R"([
        {"endTime":"2025-01-16 10:00","artistName":"John Coltrane","trackName":"Naima","msPlayed":260000},
        {"endTime":"2025-01-16 10:10","artistName":"Host","episodeName":"Skip Ep","msPlayed":500000}
    ])";

    EXPECT(store.importSpotifyHistoryJson(extended) == 1);
    EXPECT(store.importSpotifyHistoryJson(extended) == 0); // idempotent re-import
    EXPECT(store.importSpotifyHistoryJson(account) == 1);
    EXPECT(store.importSpotifyHistoryJson(account) == 0);
    EXPECT(store.size() == 2);
}

void testPlaylistIO() {
    using namespace ot::core::playlistio;
    // Windows reserved filenames
    EXPECT(sanitizeWindowsFilename("CON") == "_CON");
    EXPECT(sanitizeWindowsFilename("nul.txt") == "_nul.txt");
    EXPECT(sanitizeWindowsFilename("COM1") == "_COM1");
    EXPECT(sanitizeWindowsFilename("LPT9") == "_LPT9");
    EXPECT(sanitizeWindowsFilename("a<b>c:d/e\\f|g?h*i") == "a_b_c_d_e_f_g_h_i");

    std::vector<TrackRow> rows = {
        {"spotify:track:abc", "=CMD('calc')", "M83", "HUWD", 243000, "spotify:track:abc", "", "dX3k_QDnzHE", "2025-01-01", "", "", false},
        {"yt:EDwb9jOVRtU", "Naima", "John Coltrane", "Giant Steps", 261000, "", "", "EDwb9jOVRtU", "", "", "", false},
    };

    // CSV BOM + formula neutralization
    const std::string csv = writeCsv(rows);
    EXPECT(csv.size() >= 3 && static_cast<unsigned char>(csv[0]) == 0xEF &&
           static_cast<unsigned char>(csv[1]) == 0xBB && static_cast<unsigned char>(csv[2]) == 0xBF);
    EXPECT(csv.find("'=CMD('calc')") != std::string::npos);
    const auto parsedCsv = parse(csv, Format::CSV);
    EXPECT(parsedCsv.ok && parsedCsv.tracks.size() == 2);
    EXPECT(parsedCsv.tracks[0].title == "=CMD('calc')");

    // M3U8 round-trip
    const std::string m3u = writeM3u8("Brass Night", rows);
    const auto parsedM3u = parse(m3u, Format::M3U);
    EXPECT(parsedM3u.ok && parsedM3u.name == "Brass Night" && parsedM3u.tracks.size() == 2);

    // XSPF round-trip + XXE rejection
    const std::string xspf = writeXspf("Brass <Night>", rows);
    const auto parsedXspf = parse(xspf, Format::XSPF);
    EXPECT(parsedXspf.ok && parsedXspf.name == "Brass <Night>" && parsedXspf.tracks.size() == 2);
    const std::string xxe = R"(<?xml version="1.0"?><!DOCTYPE foo [<!ENTITY xxe SYSTEM "file:///etc/passwd">]><playlist><trackList><track><title>&xxe;</title></track></trackList></playlist>)";
    const auto rejectedXxe = parse(xxe, Format::XSPF);
    EXPECT(!rejectedXxe.ok);

    // JSON round-trip
    const std::string jsonOut = writeJson("Brass", rows);
    const auto parsedJson = parse(jsonOut, Format::JSON);
    EXPECT(parsedJson.ok && parsedJson.dialect == "omnitune" && parsedJson.tracks.size() == 2);

    // Exportify / TuneMyMusic / Soundiiz CSV dialects
    const std::string exportify = "Track URI,Track Name,Artist Name(s),Album Name,Duration (ms)\n"
                                  "spotify:track:xyz,So What,Miles Davis,Kind of Blue,562000\n";
    const auto pExp = parse(exportify, Format::CSV);
    EXPECT(pExp.ok && pExp.dialect == "exportify" && pExp.tracks.size() == 1 && pExp.tracks[0].durationMs == 562000);

    const std::string tmm = "Track name,Artist name,Album,Spotify - id\nBlue in Green,Miles Davis,Kind of Blue,1234567890123456789012\n";
    const auto pTmm = parse(tmm, Format::CSV);
    EXPECT(pTmm.ok && pTmm.dialect == "tunemymusic" && pTmm.tracks.size() == 1);

    const std::string soundiiz = "title;artist;album\nAll Blues;Miles Davis;Kind of Blue\n";
    const auto pSnd = parse(soundiiz, Format::CSV);
    EXPECT(pSnd.ok && pSnd.dialect == "soundiiz" && pSnd.tracks.size() == 1);
}

void testDownloadPersistenceAndLrc() {
    using namespace ot::audio::downloads;
    const fs::path dir = makeTempDir(L"dl");
    const fs::path src = dir / L"src.opus";
    const fs::path dest = dir / L"out.opus";
    {
        std::ofstream f(src, std::ios::binary);
        f << "FAKE_OPUS_BYTES";
    }
    ot::core::Settings settings;
    settings.set("downloadMp3Kbps", 0); // original stream mode
    settings.set("lyricsInDownloads", true);

    DownloadJobRequest req;
    req.sourcePath = src;
    req.destinationPath = dest;
    req.title = "Midnight City";
    req.artistLine = "M83";
    req.writeLrcSidecar = true;
    req.metadata.syncedLyrics = {{1000, -1, "Waiting in a car", {}}, {5200, -1, "Waiting for a ride in the dark", {}}};
    const auto res = runDownloadJob(req, settings, nullptr);
    EXPECT(res.ok);
    const fs::path lrc = dir / L"out.lrc";
    EXPECT(fs::exists(lrc));
    const auto lrcText = ot::core::readFileUtf8(lrc);
    EXPECT(lrcText.has_value() && lrcText->find("[00:01.00]Waiting in a car") != std::string::npos);

    // Queue persistence + bulk duplicate-skip
    const fs::path queueFile = dir / L"downloads.json";
    {
        DownloadQueue q;
        q.setPersistencePath(queueFile);
        DownloadJobRequest r1;
        r1.sourcePath = src;
        r1.destinationPath = dir / L"t1.opus";
        r1.videoId = "dX3k_QDnzHE";
        r1.title = "Track One";
        r1.artistLine = "Artist A";
        DownloadJobRequest r2 = r1; // duplicate videoId
        const auto bulk = q.enqueueBulk({r1, r2}, settings);
        EXPECT(bulk.enqueued == 1 && bulk.skippedDuplicate == 1);
        EXPECT(q.waitUntilIdle(std::chrono::seconds(5)));
    }
    {
        DownloadQueue q2;
        q2.setPersistencePath(queueFile);
        EXPECT(q2.load());
        const auto snap = q2.snapshot();
        EXPECT(snap.size() == 1);
        EXPECT(snap[0].status == DownloadQueueStatus::Completed);
        EXPECT(snap[0].videoId == "dX3k_QDnzHE");
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
}

} // namespace

int main() {
    testMatchOverrides();
    testSafeZip();
    testSpotifyExport();
    testSpotifyHistoryImport();
    testPlaylistIO();
    testDownloadPersistenceAndLrc();
    return ottest::report("wave1b_test");
}
