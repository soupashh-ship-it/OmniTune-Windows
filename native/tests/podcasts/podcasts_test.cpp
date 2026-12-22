#include "core/PodcastStore.h"
#include "core/PodcastChapters.h"
#include "core/Util.h"
#include "podcasts/PodcastService.h"
#include "TestHarness.h"

#include <windows.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using ot::core::PodcastStore;
using ot::core::finishPodcastChapters;
using ot::core::parsePodcastChapterTimeMs;
using ot::core::parsePodcastChaptersJson;
using ot::core::parsePodcastDurationMs;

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

void testPodcastChapterJsonAndTiming() {
    const auto parsed = parsePodcastChaptersJson(R"json({
      "Version":"1.2.0",
      "Chapters":[
        null,
        {"startTime":95.5,"endTime":130.25,"title":"Main topic","img":"https://cdn.example.test/art.jpg","url":"https://example.test/topic"},
        {"startTime":0,"title":"Opening","url":"javascript:alert(1)"},
        {"startTime":40,"title":"Excluded","toc":false},
        {"startTime":95.5,"title":"Duplicate"},
        {"startTime":-1,"title":"Invalid"},
        {"startTime":"10","title":"Not numeric"}
      ]
    })json");
    EXPECT_EQ(parsed.size(), static_cast<std::size_t>(3));
    if (parsed.size() == 3) {
        EXPECT_EQ(parsed[0].at("startMs").get<int64_t>(), 95500);
        EXPECT_EQ(parsed[0].at("title").get<std::string>(), std::string("Main topic"));
        EXPECT_EQ(parsed[0].at("imageUrl").get<std::string>(), std::string("https://cdn.example.test/art.jpg"));
        EXPECT_EQ(parsed[0].at("url").get<std::string>(), std::string("https://example.test/topic"));
        EXPECT_EQ(parsed[1].at("startMs").get<int64_t>(), 0);
        EXPECT(parsed[1].at("url").is_null());
    }
    auto chapters = parsed;
    finishPodcastChapters(chapters, 200000);
    EXPECT_EQ(chapters.size(), static_cast<std::size_t>(2));
    if (chapters.size() == 2) {
        EXPECT_EQ(chapters[0].at("startMs").get<int64_t>(), 0);
        EXPECT_EQ(chapters[0].at("endMs").get<int64_t>(), 95500);
        EXPECT_EQ(chapters[1].at("startMs").get<int64_t>(), 95500);
        EXPECT_EQ(chapters[1].at("endMs").get<int64_t>(), 130250);
    }

    auto oneChapter = parsePodcastChaptersJson(R"json({"chapters":[{"startTime":0,"title":"Entire episode"}]})json");
    finishPodcastChapters(oneChapter, 300000);
    EXPECT(oneChapter.empty());
    auto shortChapter = parsePodcastChaptersJson(R"json({"chapters":[{"startTime":30,"title":"Segment"}]})json");
    finishPodcastChapters(shortChapter, 300000);
    EXPECT_EQ(shortChapter.size(), static_cast<std::size_t>(1));
    if (!shortChapter.empty()) EXPECT_EQ(shortChapter[0].at("endMs").get<int64_t>(), 300000);

    EXPECT(parsePodcastChaptersJson("{broken").empty());
    EXPECT(parsePodcastChaptersJson(std::string(1'048'577, ' ')).empty());
    EXPECT_EQ(parsePodcastDurationMs("125.75"), 125750);
    EXPECT_EQ(parsePodcastDurationMs("01:02:03"), 3'723'000);
    EXPECT_EQ(parsePodcastChapterTimeMs("00:01:35.500"), 95'500);
    EXPECT_EQ(parsePodcastChapterTimeMs("invalid"), 0);
}

void testPodcastServiceFeedCacheChaptersOpmlAndSearch() {
    const fs::path root = tempDir() / L"svc";
    const fs::path stateFile = root / L"podcasts" / L"podcasts.json";
    const fs::path cacheDir = root / L"cache" / L"podcasts";
    std::error_code ec;
    fs::create_directories(root / L"podcasts", ec);

    const std::string rssXml =
        R"xml(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0"
     xmlns:itunes="http://www.itunes.com/dtds/podcast-1.0.dtd"
     xmlns:psc="http://podlove.org/simple-chapters"
     xmlns:podcast="https://podcastindex.org/namespace/1.0"
     xmlns:content="http://purl.org/rss/1.0/modules/content/">
  <channel>
    <title>Wave &amp; Signal</title>
    <itunes:author>Studio North</itunes:author>
    <description>&lt;p&gt;Deep audio engineering.&lt;/p&gt;</description>
    <itunes:image href="https://cdn.example.test/show.jpg" />
    <item>
      <title>Episode 12: Analog Chains</title>
      <guid>ep-12</guid>
      <pubDate>Tue, 10 Dec 2024 12:00:00 GMT</pubDate>
      <itunes:duration>00:10:00</itunes:duration>
      <itunes:season>2</itunes:season>
      <itunes:episode>12</itunes:episode>
      <enclosure url="https://cdn.example.test/ep12.mp3" type="audio/mpeg" length="12345" />
      <psc:chapters>
        <psc:chapter start="00:00:00" title="Intro" />
        <psc:chapter start="00:02:00" title="Tape Path" />
      </psc:chapters>
      <podcast:transcript url="https://cdn.example.test/ep12.vtt" type="text/vtt" language="en" />
    </item>
    <item>
      <title>Episode 11: Room Modes</title>
      <guid>ep-11</guid>
      <pubDate>Mon, 02 Dec 2024 12:00:00 GMT</pubDate>
      <itunes:duration>300</itunes:duration>
      <enclosure url="https://cdn.example.test/ep11.mp3" type="audio/mpeg" />
      <podcast:chapters url="https://cdn.example.test/ep11-chapters.json" type="application/json+chapters" />
    </item>
  </channel>
</rss>)xml";

    int feedFetches = 0;
    ot::podcasts::PodcastService svc(stateFile, cacheDir, root / L"downloads");
    svc.setHttpGetForTests([&](std::string_view url) -> std::optional<std::string> {
        if (url.find("itunes.apple.com/search") != std::string_view::npos) {
            return R"({"results":[{"feedUrl":"https://cdn.example.test/feed.xml","collectionName":"Wave & Signal","artistName":"Studio North","artworkUrl600":"https://cdn.example.test/show.jpg"}]})";
        }
        if (url.find("rss.applemarketingtools.com") != std::string_view::npos) {
            return R"({"feed":{"results":[{"id":"999","name":"Top Cast","artistName":"Top Host","artworkUrl100":"https://cdn.example.test/100x100bb.jpg"}]}})";
        }
        if (url.find("itunes.apple.com/lookup") != std::string_view::npos) {
            return R"({"results":[{"feedUrl":"https://cdn.example.test/feed.xml"}]})";
        }
        if (url == "https://cdn.example.test/feed.xml") {
            ++feedFetches;
            return rssXml;
        }
        if (url == "https://cdn.example.test/ep11-chapters.json") {
            return R"({"version":"1.2.0","chapters":[{"startTime":0,"title":"Warmup"},{"startTime":90,"title":"Acoustics"}]})";
        }
        return std::nullopt;
    });

    const auto searched = svc.searchDirectory("wave");
    EXPECT_EQ(searched.size(), static_cast<std::size_t>(1));
    const auto charts = svc.topCharts("us");
    EXPECT_EQ(charts.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(charts[0].id, std::string("apple:999"));

    // Resolve via apple:999 -> feed.xml, parse Podlove + Podcasting 2.0 tags, and hit 30-min disk cache on second call
    const auto show1 = svc.fetchFeed("apple:999", false);
    EXPECT(show1.has_value());
    EXPECT_EQ(feedFetches, 1);
    EXPECT_EQ(show1->name, std::string("Wave & Signal"));
    EXPECT_EQ(show1->episodes.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(show1->episodes[0].chapters.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(show1->episodes[0].chapters[1].title, std::string("Tape Path"));
    EXPECT_EQ(show1->episodes[0].transcripts.size(), static_cast<std::size_t>(1));

    const auto showCached = svc.fetchFeed("https://cdn.example.test/feed.xml", false);
    EXPECT(showCached.has_value());
    EXPECT_EQ(feedFetches, 1);   // served from 30m XML disk cache

    // Load remote JSON chapters for episode 11
    const auto ch11 = svc.loadChapters(show1->episodes[1]);
    EXPECT_EQ(ch11.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(ch11[1].title, std::string("Acoustics"));

    // Subscribe + SavedTimeMs + OPML export/import into fresh service
    EXPECT(svc.subscribe(*show1));
    svc.addSavedTimeMs(show1->feedUrl, 4500);
    EXPECT_EQ(svc.totalSavedTimeMs(), int64_t{4500});
    EXPECT_EQ(svc.recentEpisodesAcrossSubscriptions().size(), static_cast<std::size_t>(2));

    const fs::path opmlFile = root / L"export.opml";
    EXPECT(svc.exportOpml(opmlFile));

    const fs::path root2 = root / L"reimport";
    ot::podcasts::PodcastService svc2(root2 / L"podcasts" / L"podcasts.json", root2 / L"cache" / L"podcasts",
                                     root2 / L"downloads");
    svc2.setHttpGetForTests([&](std::string_view url) -> std::optional<std::string> {
        return url == "https://cdn.example.test/feed.xml" ? std::optional<std::string>(rssXml) : std::nullopt;
    });
    EXPECT_EQ(svc2.importOpml(opmlFile), 1);
    EXPECT_EQ(svc2.subscriptions().size(), static_cast<std::size_t>(1));
    EXPECT(svc2.unsubscribe(show1->feedUrl));
    EXPECT(svc2.subscriptions().empty());
}

void testTranscriptAutoDetectionActiveCueAndCacheRoundTrip() {
    // 1) VTT auto-detection with speaker tags
    const std::string vtt =
        "WEBVTT\n\n"
        "00:00:01.000 --> 00:00:04.500\n"
        "<v Alice>Hello listeners</v>\n\n"
        "00:00:05.000 --> 00:00:09.000\n"
        "Welcome back to the show.\n";
    const auto vttCues = ot::core::parsePodcastTranscriptAuto(vtt, "text/vtt");
    EXPECT_EQ(vttCues.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(vttCues[0].startMs, int64_t{1000});
    EXPECT_EQ(vttCues[0].speaker, std::string("Alice"));
    EXPECT_EQ(vttCues[0].text, std::string("Hello listeners"));
    EXPECT_EQ(vttCues[1].startMs, int64_t{5000});

    // 2) SRT auto-detection with comma decimals
    const std::string srt =
        "1\n"
        "00:01:02,250 --> 00:01:05,750\n"
        "Second minute starts here.\n";
    const auto srtCues = ot::core::parsePodcastTranscriptAuto(srt, "https://cdn.example.test/ep.srt");
    EXPECT_EQ(srtCues.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(srtCues[0].startMs, int64_t{62250});
    EXPECT_EQ(srtCues[0].endMs, int64_t{65750});

    // 3) JSON auto-detection with case-insensitive hint
    const std::string jsonDoc = R"json({
      "version": "1.0.0",
      "segments": [
        {"speaker": "Host", "startTime": 0.0, "endTime": 12.5, "body": "Opening remarks"},
        {"speaker": "Guest", "startTime": 12.5, "endTime": 25.0, "body": "Deep dive"}
      ]
    })json";
    const auto jsonCues = ot::core::parsePodcastTranscriptAuto(jsonDoc, "APPLICATION/JSON");
    EXPECT_EQ(jsonCues.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(jsonCues[0].speaker, std::string("Host"));
    EXPECT_EQ(jsonCues[1].startMs, int64_t{12500});
    EXPECT_EQ(jsonCues[1].text, std::string("Deep dive"));

    // 4) Active cue tracking
    EXPECT_EQ(ot::core::activeTranscriptCueIndex(jsonCues, -1), -1);
    EXPECT_EQ(ot::core::activeTranscriptCueIndex(jsonCues, 0), 0);
    EXPECT_EQ(ot::core::activeTranscriptCueIndex(jsonCues, 12499), 0);
    EXPECT_EQ(ot::core::activeTranscriptCueIndex(jsonCues, 12500), 1);
    EXPECT_EQ(ot::core::activeTranscriptCueIndex(jsonCues, 999999), 1);

    // 5) Ranking prefers JSON > VTT > SRT and drops non-HTTP(S) links
    const auto ranked = ot::podcasts::PodcastService::rankTranscriptLinks({
        {"file:///C:/secret.txt", "text/plain", "en"},
        {"https://cdn.example.test/ep.srt", "application/x-subrip", "en"},
        {"https://cdn.example.test/ep.vtt", "text/vtt", "en"},
        {"https://cdn.example.test/ep.json", "application/json", "en"},
    });
    EXPECT_EQ(ranked.size(), static_cast<std::size_t>(3));
    EXPECT_EQ(ranked[0].mimeType, std::string("application/json"));
    EXPECT_EQ(ranked[1].mimeType, std::string("text/vtt"));
    EXPECT_EQ(ranked[2].mimeType, std::string("application/x-subrip"));

    // 6) Disk cache round-trip + 4 MiB cap
    const fs::path root = tempDir();
    ot::podcasts::PodcastService svc(root / L"podcasts.json", root / L"cache", root / L"downloads");
    int fetches = 0;
    svc.setHttpGetForTests([&](std::string_view url) -> std::optional<std::string> {
        ++fetches;
        if (url == "https://cdn.example.test/huge.vtt") return std::string(4 * 1024 * 1024 + 64, 'a');
        if (url == "https://cdn.example.test/ep1.json") return jsonDoc;
        return std::nullopt;
    });
    ot::podcasts::PodcastEpisode ep;
    ep.id = "ep-tx";
    ep.transcripts = {{"https://cdn.example.test/ep1.json", "application/json", "en"}};
    std::string chosenUrl;
    const auto loaded1 = svc.loadTranscript(ep, &chosenUrl);
    EXPECT_EQ(fetches, 1);
    EXPECT_EQ(chosenUrl, std::string("https://cdn.example.test/ep1.json"));
    EXPECT_EQ(loaded1.size(), static_cast<std::size_t>(2));

    // Fresh service instance with network disabled reads from cache/transcripts.
    ot::podcasts::PodcastService svcOffline(root / L"podcasts.json", root / L"cache", root / L"downloads");
    svcOffline.setHttpGetForTests([](std::string_view) -> std::optional<std::string> { return std::nullopt; });
    const auto loaded2 = svcOffline.loadTranscript(ep);
    EXPECT_EQ(loaded2.size(), static_cast<std::size_t>(2));
    EXPECT_EQ(loaded2[1].text, std::string("Deep dive"));

    // Rejects transcript > 4 MiB.
    ot::podcasts::PodcastEpisode hugeEp;
    hugeEp.id = "ep-huge";
    hugeEp.transcripts = {{"https://cdn.example.test/huge.vtt", "text/vtt", "en"}};
    std::string hugeErr;
    EXPECT(svc.loadTranscript(hugeEp, nullptr, &hugeErr).empty());
    EXPECT(!hugeErr.empty());

    // Batch G1 (P1-12): deleteEpisodeDownload refuses to remove files outside downloads/Podcasts.
    const fs::path outsideFile = root / L"do-not-delete.mp3";
    {
        std::ofstream out(outsideFile, std::ios::binary | std::ios::trunc);
        out << "keep me";
    }
    const fs::path pState = root / L"bound-podcasts.json";
    {
        PodcastStore st;
        st.load(pState);
        st.setDownloadedFile("ep-outside", outsideFile);
    }
    ot::podcasts::PodcastService svcBound(pState, root / L"cache", root / L"downloads");
    (void)svcBound.deleteEpisodeDownload("ep-outside");
    EXPECT(fs::exists(outsideFile));

    std::error_code ec;
    fs::remove_all(root, ec);
}

void testBatchH2PodcastBoundsAndValidation() {
    // 1. OPML filters non-HTTP(S) schemes and caps feed count at 512.
    std::string opml = "<opml version=\"2.0\"><body>";
    opml += "<outline xmlUrl=\"file:///C:/Windows/win.ini\"/>";
    opml += "<outline xmlUrl=\"javascript:alert(1)\"/>";
    for (int i = 0; i < 600; ++i) {
        opml += "<outline xmlUrl=\"https://example.test/feed/" + std::to_string(i) + ".xml\"/>";
    }
    opml += "</body></opml>";
    const auto urls = ot::podcasts::PodcastService::parseOpmlFeedUrls(opml);
    EXPECT_EQ(urls.size(), static_cast<std::size_t>(512));
    EXPECT_EQ(urls.front(), std::string("https://example.test/feed/0.xml"));

    // 2. RSS filters non-HTTP enclosure URLs, decodes non-ASCII HTML entities, and clamps season/episode safely.
    const std::string rss =
        "<rss version=\"2.0\" xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel>"
        "<title>Test</title><description>Caf&#233; &#x1F3A7;</description>"
        "<item><title>Bad</title><enclosure url=\"file:///C:/bad.mp3\" type=\"audio/mpeg\"/></item>"
        "<item><title>Good</title><guid>g1</guid><enclosure url=\"https://cdn.example.test/ep.mp3\" type=\"audio/mpeg\"/>"
        "<itunes:season>9999999999999999999999</itunes:season><itunes:episode>42</itunes:episode></item>"
        "</channel></rss>";
    const auto parsed = ot::podcasts::PodcastService::parseRssFeedXml(rss, "https://example.test/rss.xml");
    EXPECT(parsed.has_value());
    if (parsed) {
        EXPECT_EQ(parsed->episodes.size(), static_cast<std::size_t>(1));
        EXPECT_EQ(parsed->episodes[0].episodeNumber, 42);
        EXPECT_EQ(parsed->episodes[0].seasonNumber, 0);
        EXPECT(parsed->description.find("Caf\xC3\xA9") != std::string::npos);
        EXPECT(parsed->description.find("\xF0\x9F\x8E\xA7") != std::string::npos);
    }

    // 3. Deeply nested XML (> 64 levels) is rejected safely.
    std::string deepXml;
    for (int i = 0; i < 80; ++i) deepXml += "<a>";
    for (int i = 0; i < 80; ++i) deepXml += "</a>";
    EXPECT(!ot::podcasts::PodcastService::parseRssFeedXml(deepXml, "https://example.test/deep.xml").has_value());

    // 4. Malformed duration with excessive colons returns 0.
    EXPECT_EQ(parsePodcastDurationMs("1:2:3:4:5"), static_cast<int64_t>(0));
}

} // namespace

int main() {
    testStateProgressDownloadsAndSavedTime();
    testLegacyListAndCorruptRecovery();
    testPodcastChapterJsonAndTiming();
    testPodcastServiceFeedCacheChaptersOpmlAndSearch();
    testTranscriptAutoDetectionActiveCueAndCacheRoundTrip();
    testBatchH2PodcastBoundsAndValidation();
    return ottest::report("podcasts_test");
}
