#include "core/PodcastChapters.h"
#include "core/ShareCard.h"
#include "core/SongRecognizer.h"
#include "core/StorageSync.h"
#include "core/WorldMap.h"
#include "lyrics/SongFacts.h"
#include "lyrics/Translate.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++gFailures;
    }
}

std::string mkUrl(const char* scheme, const char* host, const char* path) {
    return std::string(scheme) + "://" + host + path;
}

std::filesystem::path makeTempDir(const char* tag) {
    auto p = std::filesystem::temp_directory_path() / (std::string("omnitune_wave2c_") + tag);
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    std::filesystem::create_directories(p, ec);
    return p;
}

// 1. Lyrics Translation (D5-09)
void testLyricsTranslation() {
    check(ot::lyrics::normalizeLanguageCode("pt-BR") == "pt", "normalize pt-BR -> pt");
    check(ot::lyrics::normalizeLanguageCode("iw") == "he", "normalize iw -> he");
    check(ot::lyrics::normalizeLanguageCode("zh-Hans") == "zh-CN", "normalize zh-Hans -> zh-CN");
    check(ot::lyrics::sameLanguage("en-US", "EN"), "sameLanguage en-US == EN");
    check(!ot::lyrics::sameLanguage("en", "ja"), "sameLanguage en != ja");

    // HTTPS + exact host allowlist
    check(ot::lyrics::isAllowedTranslateUrl(ot::lyrics::buildGoogleTranslateUrl("es")),
          "buildGoogleTranslateUrl allowed");
    check(!ot::lyrics::isAllowedTranslateUrl(mkUrl("http", "translate.googleapis.com", "/translate_a/single")),
          "translate reject http");
    check(!ot::lyrics::isAllowedTranslateUrl(mkUrl("https", "evil.example", "/translate_a/single")),
          "translate reject unknown host");
    check(!ot::lyrics::isAllowedTranslateUrl(mkUrl("https", "127.0.0.1", "/translate_a/single")),
          "translate reject loopback");

    // TTML own translation short-circuit
    ot::lyrics::RichLyrics rich;
    rich.language = "es";
    ot::lyrics::RichLine l1;
    l1.text = L"Hola mundo";
    l1.translation = L"Hello world";
    rich.lines.push_back(l1);

    int transportCalls = 0;
    auto fakePost = [&](std::string_view, const std::vector<std::pair<std::string, std::string>>&, std::string_view) {
        ++transportCalls;
        ot::core::HttpResponse r;
        r.status = 200;
        r.body = R"([[["Hello world","Hola mundo",null,null,1]],null,"es"])";
        return r;
    };

    auto ownRes = ot::lyrics::translateLyrics(rich, "en", fakePost);
    check(ownRes.ok && ownRes.fromOwnTranslation && transportCalls == 0, "TTML own translation short-circuits network");
    check(ownRes.lines.size() == 1 && ownRes.lines[0] == L"Hello world", "TTML own translation text matches");

    // Chunked Google Translate + binary-split fallback on mismatched newline count
    std::vector<std::wstring> srcLines = {L"Line one", L"Line two"};
    int splitCalls = 0;
    auto splitTransport = [&](std::string_view, const std::vector<std::pair<std::string, std::string>>&, std::string_view body) {
        ++splitCalls;
        ot::core::HttpResponse r;
        r.status = 200;
        if (splitCalls == 1) {
            // Return only 1 line instead of 2 to force binary split
            r.body = R"([[["Linea uno merged","Line one",null,null,1]],null,"en"])";
        } else if (body.find("one") != std::string_view::npos) {
            r.body = R"([[["Linea uno","Line one",null,null,1]],null,"en"])";
        } else {
            r.body = R"([[["Linea dos","Line two",null,null,1]],null,"en"])";
        }
        return r;
    };
    auto trRes = ot::lyrics::translateLines(srcLines, "es", splitTransport);
    check(trRes.ok && trRes.lines.size() == 2, "binary-split alignment recovers exact line count");
    check(splitCalls == 3, "binary-split executed 1 combined + 2 split calls");
    check(trRes.lines[0] == L"Linea uno" && trRes.lines[1] == L"Linea dos", "binary-split translated lines match");

    // Atomic TranslateCache round-trip
    auto dir = makeTempDir("translate");
    auto cacheFile = dir / "translate-cache.json";
    {
        ot::lyrics::TranslateCache cache(cacheFile);
        cache.put("track:1", "es", trRes);
        check(cache.save(), "TranslateCache::save succeeds");
    }
    {
        ot::lyrics::TranslateCache reloaded(cacheFile);
        auto hit = reloaded.find("track:1", "es");
        check(hit.has_value() && hit->fromCache && hit->lines.size() == 2 && hit->lines[1] == L"Linea dos",
              "TranslateCache reloads persisted lines");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// 2. Song Facts / About the Song (D4-20)
void testSongFacts() {
    check(ot::lyrics::isAllowedSongFactsUrl(mkUrl("https", "genius.com", "/api/search/song?q=test")),
          "genius.com allowed");
    check(ot::lyrics::isAllowedSongFactsUrl(mkUrl("https", "api.genius.com", "/songs/123")),
          "api.genius.com allowed");
    check(ot::lyrics::isAllowedSongFactsUrl(mkUrl("https", "musicbrainz.org", "/ws/2/recording")),
          "musicbrainz.org allowed");
    check(!ot::lyrics::isAllowedSongFactsUrl(mkUrl("http", "genius.com", "/api/search/song")),
          "genius http rejected");
    check(!ot::lyrics::isAllowedSongFactsUrl(mkUrl("https", "192.168.1.1", "/songs/1")),
          "private IP rejected");

    const std::string searchJson = R"({
        "response": {
            "sections": [{
                "hits": [{
                    "result": {
                        "id": 98765,
                        "title": "Midnight City",
                        "primary_artist": {"name": "M83"}
                    }
                }]
            }]
        }
    })";
    auto songId = ot::lyrics::parseGeniusSongSearchId(searchJson, "Midnight City", "M83");
    check(songId.has_value() && *songId == 98765, "parseGeniusSongSearchId extracts matching ID");
    // Batch G1 (P1-36 / P1-37): empty expected fields and malformed JSON types must not match or throw.
    auto emptyRes = ot::lyrics::parseGeniusSongSearchId(searchJson, "", "");
    check(!emptyRes.has_value(), "parseGeniusSongSearchId rejects empty title/artist");
    auto badMatch = ot::lyrics::parseGeniusSongSearchId(
        R"({"response":{"hits":[{"result":{"id":55,"title":"","artist_names":""}},{"result":{"id":"bad","title":null,"artist_names":123}}]}})",
        "Midnight City", "M83");
    check(!badMatch.has_value(), "parseGeniusSongSearchId rejects empty/malformed hit fields");

    const std::string detailJson = R"JSON({
        "response": {
            "song": {
                "title": "Midnight City",
                "primary_artist": {"name": "M83"},
                "description": {"plain": "Written as a nostalgic synth anthem about Los Angeles at night."},
                "release_date_for_display": "August 16, 2011",
                "album": {"name": "Hurry Up, We're Dreaming"},
                "song_relationships": [
                    {"relationship_type": "sampled_in", "songs": [{"title": "Wait", "primary_artist": {"name": "Example Artist"}}]},
                    {"relationship_type": "covered_by", "songs": [{"title": "Midnight City (Acoustic)", "primary_artist": {"name": "Cover Band"}}]}
                ]
            }
        }
    })JSON";
    auto facts = ot::lyrics::parseGeniusSongDetails(detailJson);
    check(facts.has_value() && facts->source == "genius", "parseGeniusSongDetails succeeds");
    check(facts->album == "Hurry Up, We're Dreaming", "Genius album parsed");
    check(facts->relations.size() == 2, "Genius relations parsed");
    check(facts->relations[0].kind == ot::lyrics::SongRelationKind::SampledIn, "sampled_in kind mapped");
    check(facts->relations[1].kind == ot::lyrics::SongRelationKind::CoveredBy, "covered_by kind mapped");

    // MusicBrainz fallback when Genius returns empty
    auto mbFallback = [](std::string_view url, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse r;
        if (url.find("musicbrainz.org") != std::string_view::npos) {
            r.status = 200;
            r.body = R"({"recordings":[{"title":"Midnight City","first-release-date":"2011-08-16","artist-credit":[{"name":"M83"}],"releases":[{"title":"Hurry Up, We're Dreaming"}]}]})";
        } else {
            r.status = 404;
        }
        return r;
    };
    auto mbFacts = ot::lyrics::fetchSongFacts("Midnight City", "M83", mbFallback);
    check(mbFacts.has_value() && mbFacts->source == "musicbrainz" && mbFacts->releaseDate == "2011-08-16",
          "MusicBrainz fallback populates SongFacts when Genius fails");
}

// 3. Share Card Offscreen PNG Renderer (D4-21, D5-11)
void testShareCard() {
    auto sq = ot::core::shareCardPixelSize(ot::core::ShareCardRatio::Square);
    auto st = ot::core::shareCardPixelSize(ot::core::ShareCardRatio::Story);
    auto wd = ot::core::shareCardPixelSize(ot::core::ShareCardRatio::Wide);
    check(sq.first == 1080 && sq.second == 1080, "Square ratio is 1080x1080");
    check(st.first == 1080 && st.second == 1920, "Story ratio is 1080x1920");
    check(wd.first == 1920 && wd.second == 1080, "Wide ratio is 1920x1080");

    std::vector<std::wstring> manyLines = {L"1", L"2", L"3", L"4", L"5", L"6", L"7", L"8"};
    auto clamped = ot::core::clampShareLyricLines(manyLines, 1, 10);
    check(clamped.size() == ot::core::kMaxShareLyricLines && clamped.front() == L"2" && clamped.back() == L"7",
          "clampShareLyricLines enforces 1..6 line cap");

    auto dir = makeTempDir("sharecard");
    auto outPng = dir / "lyrics_card.png";
    ot::core::ShareCardSpec spec;
    spec.ratio = ot::core::ShareCardRatio::Square;
    spec.style = ot::core::ShareCardStyle::Gradient;
    spec.centered = true;
    spec.title = L"Midnight City";
    spec.artist = L"M83";
    spec.album = L"Hurry Up, We're Dreaming";
    spec.lyricLines = {L"Waiting in a car", L"Waiting for a ride in the dark"};

    std::string err;
    check(ot::core::saveShareCardPng(spec, outPng, &err), "saveShareCardPng writes 1080px PNG atomically");
    check(std::filesystem::exists(outPng) && std::filesystem::file_size(outPng) > 1000,
          "saved PNG is non-empty");

    // Verify PNG signature header (89 50 4E 47 0D 0A 1A 0A)
    std::ifstream ifs(outPng, std::ios::binary);
    uint8_t sig[8] = {};
    ifs.read(reinterpret_cast<char*>(sig), 8);
    check(sig[0] == 0x89 && sig[1] == 0x50 && sig[2] == 0x4E && sig[3] == 0x47,
          "saved share card has valid PNG magic bytes");

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// 4. Song Recognition / Shazam (D4-22)
void testSongRecognizer() {
    auto u1 = ot::core::generateShazamUuidV4();
    auto u2 = ot::core::generateShazamUuidV4();
    check(u1.size() == 36 && u1[14] == '4' && u1 != u2, "generateShazamUuidV4 produces unique uppercase v4 UUIDs");

    auto url = ot::core::buildShazamDiscoveryUrl(u1, u2);
    check(ot::core::isAllowedShazamUrl(url), "Shazam discovery v5 URL passes strict allowlist");
    check(!ot::core::isAllowedShazamUrl(mkUrl("http", "amp.shazam.com", "/discovery/v5")),
          "Shazam rejects http");
    check(!ot::core::isAllowedShazamUrl(mkUrl("https", "evil.example", "/discovery/v5")),
          "Shazam rejects unknown host");

    std::vector<int16_t> pcm(16000, 0);
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<int16_t>(std::sin(static_cast<double>(i) * 0.15) * 12000.0);
    }
    auto sigUri = ot::core::buildShazamSignatureUri(pcm, 16000);
    check(sigUri.rfind("data:audio/vnd.shazam.sig;base64,", 0) == 0 && sigUri.size() > 40,
          "buildShazamSignatureUri produces valid base64 Shazam signature URI");

    auto mockShazam = [](std::string_view, const std::vector<std::pair<std::string, std::string>>&, std::string_view) {
        ot::core::HttpResponse r;
        r.status = 200;
        r.body = R"({
            "matches": [{"offset": 42.5}],
            "track": {
                "key": "554433",
                "title": "Instant Crush",
                "subtitle": "Daft Punk feat. Julian Casablancas",
                "isrc": "USQX91300105",
                "genres": {"primary": "Electronic"},
                "sections": [{"type": "SONG", "metadata": [
                    {"title": "Album", "text": "Random Access Memories"},
                    {"title": "Released", "text": "2013"}
                ]}]
            }
        })";
        return r;
    };
    auto out = ot::core::recognizeSignature(sigUri, 4500, mockShazam);
    check(out.ok && out.matched && out.track.title == "Instant Crush" && out.track.album == "Random Access Memories",
          "recognizeSignature parses Shazam discovery v5 track metadata");

    auto dir = makeTempDir("shazam");
    auto histPath = dir / "recognition-history.json";
    {
        ot::core::RecognitionHistoryStore store(histPath);
        store.record(out.track);
        check(store.save(), "RecognitionHistoryStore::save succeeds");
    }
    {
        ot::core::RecognitionHistoryStore reloaded(histPath);
        auto rows = reloaded.entries();
        check(rows.size() == 1 && rows[0].title == "Instant Crush" && rows[0].isrc == "USQX91300105",
              "RecognitionHistoryStore reloads atomically");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// 5. Podcast Chapters, Transcripts & Per-Show Overrides (D7-06, D7-07, D7-09)
void testPodcastsWave2c() {
    // WebVTT transcript
    const std::string vtt =
        "WEBVTT\n\n"
        "00:00:01.000 --> 00:00:04.500\n"
        "<v Host>Welcome back to the show.\n\n"
        "00:00:05.000 --> 00:00:09.000\n"
        "Today we cover lossless audio.\n";
    auto cues = ot::core::parsePodcastTranscriptVtt(vtt);
    check(cues.size() == 2, "parsePodcastTranscriptVtt parses 2 cues");
    check(cues[0].speaker == "Host" && cues[0].text == "Welcome back to the show.", "VTT speaker tag parsed");
    check(ot::core::activeTranscriptCueIndex(cues, 6500) == 1, "activeTranscriptCueIndex tracks position");

    // SRT transcript
    const std::string srt =
        "1\n00:00:02,000 --> 00:00:05,000\nFirst subtitle line\n\n"
        "2\n00:00:06,000 --> 00:00:10,000\nSecond subtitle line\n";
    auto srtCues = ot::core::parsePodcastTranscriptAuto(srt, "text/srt");
    check(srtCues.size() == 2 && srtCues[1].startMs == 6000, "parsePodcastTranscriptAuto handles SRT");

    // JSON transcript
    const std::string js = R"({"segments":[{"startTime":12.5,"endTime":16.0,"speaker":"Guest","body":"Hello there"}]})";
    auto jsCues = ot::core::parsePodcastTranscriptJson(js);
    check(jsCues.size() == 1 && jsCues[0].startMs == 12500 && jsCues[0].speaker == "Guest",
          "parsePodcastTranscriptJson parses Podcasting 2.0 JSON transcript");

    // Synthetic ID3v2.3 CHAP frame with embedded TIT2
    std::vector<uint8_t> id3;
    auto pushU32BE = [&](uint32_t v) {
        id3.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
        id3.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        id3.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        id3.push_back(static_cast<uint8_t>(v & 0xFF));
    };
    // Build TIT2 sub-frame ("Intro")
    std::vector<uint8_t> tit2 = {'T', 'I', 'T', '2', 0, 0, 0, 6, 0, 0, 0, 'I', 'n', 't', 'r', 'o'};
    std::vector<uint8_t> chapPayload = {'c', 'h', '1', 0};
    auto appendBE = [](std::vector<uint8_t>& v, uint32_t x) {
        v.push_back(static_cast<uint8_t>((x >> 24) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 16) & 0xFF));
        v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
        v.push_back(static_cast<uint8_t>(x & 0xFF));
    };
    appendBE(chapPayload, 15000); // startMs
    appendBE(chapPayload, 45000); // endMs
    appendBE(chapPayload, 0xFFFFFFFFu);
    appendBE(chapPayload, 0xFFFFFFFFu);
    chapPayload.insert(chapPayload.end(), tit2.begin(), tit2.end());

    uint32_t frameTotal = 10u + static_cast<uint32_t>(chapPayload.size());
    id3 = {'I', 'D', '3', 3, 0, 0,
           static_cast<uint8_t>((frameTotal >> 21) & 0x7F),
           static_cast<uint8_t>((frameTotal >> 14) & 0x7F),
           static_cast<uint8_t>((frameTotal >> 7) & 0x7F),
           static_cast<uint8_t>(frameTotal & 0x7F),
           'C', 'H', 'A', 'P'};
    pushU32BE(static_cast<uint32_t>(chapPayload.size()));
    id3.push_back(0);
    id3.push_back(0);
    id3.insert(id3.end(), chapPayload.begin(), chapPayload.end());

    auto id3Chaps = ot::core::parseId3Chapters(id3);
    check(id3Chaps.size() == 1 && id3Chaps[0]["title"] == "Intro" && id3Chaps[0]["startMs"] == 15000,
          "parseId3Chapters extracts ID3v2 CHAP + TIT2 title");

    // Synthetic MP4 chpl atom
    std::vector<uint8_t> chpl = {
        0, 0, 0, 32, 'c', 'h', 'p', 'l',
        1, 0, 0, 0, // version 1
        0, 0, 0, 0, // reserved
        1,          // entry count = 1
        0, 0, 0, 0, 0x05, 0xF5, 0xE1, 0x00, // 100,000,000 ticks (100ns) = 10,000ms
        5, 'C', 'h', 'a', 'p', '1', 0
    };
    chpl[3] = static_cast<uint8_t>(chpl.size());
    auto mp4Chaps = ot::core::parseMp4Chapters(chpl);
    check(mp4Chaps.size() == 1 && mp4Chaps[0]["title"] == "Chap1" && mp4Chaps[0]["startMs"] == 10000,
          "parseMp4Chapters extracts MP4 chpl atom");

    // Per-show SpeechDsp overrides
    auto dir = makeTempDir("podcast_prefs");
    auto prefFile = dir / "podcast-prefs.json";
    {
        ot::core::PodcastShowPrefsStore store(prefFile);
        ot::core::PodcastShowSpeechOverride ov;
        ov.hasOverride = true;
        ov.silenceTrim = true;
        ov.voiceBoost = true;
        ov.speed = 1.25f;
        store.set("show:waveform", ov);
        check(store.save(), "PodcastShowPrefsStore::save succeeds");
    }
    {
        ot::core::PodcastShowPrefsStore reloaded(prefFile);
        auto got = reloaded.get("show:waveform");
        check(got.has_value() && got->silenceTrim && got->voiceBoost && std::abs(got->speed - 1.25f) < 0.01f,
              "PodcastShowPrefsStore persists per-show overrides");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// 6. Storage Management & Auto-Sync Rules (D7-20, D7-24)
void testStorageSync() {
    auto dir = makeTempDir("storage");
    auto dlDir = dir / "downloads";
    auto audioDir = dir / "audio_cache";
    auto coverDir = dir / "cover_cache";
    auto lyricsDir = dir / "lyrics_cache";
    std::filesystem::create_directories(dlDir);
    std::filesystem::create_directories(audioDir);
    std::filesystem::create_directories(coverDir);
    std::filesystem::create_directories(lyricsDir);

    {
        std::ofstream f(audioDir / "a.bin", std::ios::binary);
        f << std::string(4096, 'x');
    }
    {
        std::ofstream f(coverDir / "c.png", std::ios::binary);
        f << std::string(2048, 'y');
    }

    auto rep = ot::core::scanStorageUsage(dlDir, audioDir, coverDir, lyricsDir);
    check(rep.categories.size() == 4 && rep.totalBytes == 6144, "scanStorageUsage sums all 4 categories accurately");
    auto dupRep = ot::core::scanStorageUsage(audioDir, audioDir, coverDir, lyricsDir);
    check(dupRep.totalBytes == 6144, "scanStorageUsage deduplicates overlapping/duplicate paths");

    auto freed = ot::core::clearStorageCategory(coverDir);
    check(freed == 2048, "clearStorageCategory deletes category files and reports freed bytes");

    // Auto-sync plan with storage cap enforcement
    ot::core::DownloadSyncRules rules;
    rules.syncLikedSongs = true;
    rules.storageCapMb = 10; // 10 MB cap
    rules.excludedTrackIds = {"t_excluded"};

    std::vector<ot::core::SyncCandidate> cands = {
        {"t1", "liked", 6ULL * 1024 * 1024, false, 1},
        {"t2", "liked", 6ULL * 1024 * 1024, false, 2},
        {"t_excluded", "liked", 2ULL * 1024 * 1024, false, 3},
        {"t_orphan", "playlist:old", 3ULL * 1024 * 1024, true, 4},
    };
    auto plan = ot::core::computeDownloadSyncPlan(rules, cands, 0);
    check(plan.toDownload.size() == 1 && plan.toDownload[0] == "t1",
          "computeDownloadSyncPlan enforces storage cap and excludes excludedTrackIds");
    check(plan.capReached, "computeDownloadSyncPlan flags capReached");
    check(plan.toEvict.size() == 1 && plan.toEvict[0] == "t_orphan",
          "computeDownloadSyncPlan marks un-synced downloaded track for eviction");

    // Atomic DownloadSyncStore
    auto syncFile = dir / "sync.json";
    {
        ot::core::DownloadSyncStore store(syncFile);
        store.toggleLikedSync();
        store.setStorageCapMb(4096);
        check(store.save(), "DownloadSyncStore::save succeeds");
    }
    {
        ot::core::DownloadSyncStore reloaded(syncFile);
        auto r = reloaded.rules();
        check(r.syncLikedSongs && r.storageCapMb == 4096, "DownloadSyncStore reloads rules cleanly");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

// 7. Listening World Map & Equal Earth Projection (D7-30)
void testWorldMap() {
    auto eq0 = ot::core::projectEqualEarth(0.0, 0.0);
    auto eqNy = ot::core::projectEqualEarth(40.7, -74.0);
    auto eqTy = ot::core::projectEqualEarth(35.6, 139.7);
    check(std::abs(eq0.x) < 0.001f && std::abs(eq0.y) < 0.001f, "Equal Earth origin projects to (0,0)");
    check(eqNy.x < 0.0f && eqNy.y > 0.0f, "New York projects to NW quadrant");
    check(eqTy.x > 0.0f && eqTy.y > 0.0f, "Tokyo projects to NE quadrant");

    check(ot::core::normalizeMapCountryCode("xg") == "DE", "XG normalizes to DE");
    check(ot::core::normalizeMapCountryCode("DD") == "DE", "DD normalizes to DE");
    check(ot::core::normalizeMapCountryCode("XW").empty(), "XW (Worldwide) dropped");
    check(ot::core::normalizeMapCountryCode("jp") == "JP", "jp normalizes to JP");

    const std::string mbJson = R"({"artists":[{"name":"Daft Punk","country":"FR"}]})";
    check(ot::core::parseMusicBrainzArtistCountry(mbJson) == "FR",
          "parseMusicBrainzArtistCountry extracts normalized country");

    auto dir = makeTempDir("worldmap");
    auto cachePath = dir / "artist-countries.json";
    {
        ot::core::ArtistCountryStore store(cachePath);
        store.put("Daft Punk", "FR", 1700000000);
        store.put("M83", "FR", 1700000000);
        store.put("Nujabes", "JP", 1700000000);
        check(store.save(), "ArtistCountryStore::save succeeds");
    }
    {
        ot::core::ArtistCountryStore reloaded(cachePath);
        auto fr = reloaded.lookup("Daft Punk", 1700000100);
        check(fr.has_value() && *fr == "FR", "ArtistCountryStore reloads persisted artist country");

        std::vector<ot::core::HistoryEntry> hist;
        for (int i = 0; i < 3; ++i) {
            ot::core::HistoryEntry e;
            e.artistName = "Daft Punk";
            e.trackName = "Track " + std::to_string(i);
            e.durationMs = 200000;
            hist.push_back(e);
        }
        ot::core::HistoryEntry eJp;
        eJp.artistName = "Nujabes";
        eJp.trackName = "Feather";
        eJp.durationMs = 180000;
        hist.push_back(eJp);

        auto stats = ot::core::aggregateListeningByCountry(hist, reloaded, 1700000100);
        check(stats.size() == 2 && stats[0].code == "FR" && stats[0].playCount == 3 && stats[1].code == "JP",
              "aggregateListeningByCountry ranks countries by playCount desc");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

} // namespace

int main() {
    testLyricsTranslation();
    testSongFacts();
    testShareCard();
    testSongRecognizer();
    testPodcastsWave2c();
    testStorageSync();
    testWorldMap();

    if (gFailures > 0) {
        std::cerr << "wave2c_test FAILED (" << gFailures << " failures)\n";
        return 1;
    }
    std::cout << "wave2c_test PASSED (all Wave 2C checks green)\n";
    return 0;
}
