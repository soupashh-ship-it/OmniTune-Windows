#include "lyrics/LyricsCache.h"
#include "lyrics/LyricsLanguage.h"
#include "lyrics/LyricsProvider.h"
#include "lyrics/LyricsSync.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <miniz.h>
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const std::wstring& tag) {
        const fs::path root = fs::temp_directory_path();
        path = root / (tag + L"_" + std::to_wstring(::GetCurrentProcessId()) + L"_" +
                       std::to_wstring(::GetTickCount64()));
        std::error_code ec;
        fs::create_directories(path, ec);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string buildFakeKrc(std::string_view plainKrc) {
    mz_ulong compBound = ::mz_compressBound(static_cast<mz_ulong>(plainKrc.size()));
    std::vector<uint8_t> deflated(compBound);
    mz_ulong compLen = compBound;
    const int rc = ::mz_compress(deflated.data(), &compLen,
                                 reinterpret_cast<const unsigned char*>(plainKrc.data()),
                                 static_cast<mz_ulong>(plainKrc.size()));
    if (rc != MZ_OK) return {};
    deflated.resize(compLen);

    static constexpr std::array<uint8_t, 16> kKey{
        0x40, 0x47, 0x61, 0x77, 0x5E, 0x32, 0x74, 0x47,
        0x51, 0x36, 0x31, 0x2D, 0xCE, 0xD2, 0x6E, 0x69,
    };
    std::string out = "krc1";
    out.reserve(4 + deflated.size());
    for (std::size_t i = 0; i < deflated.size(); ++i) {
        out.push_back(static_cast<char>(deflated[i] ^ kKey[i % kKey.size()]));
    }
    return out;
}

void writeBe32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void writeSyncSafe(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 21) & 0x7F));
    buf.push_back(static_cast<uint8_t>((v >> 14) & 0x7F));
    buf.push_back(static_cast<uint8_t>((v >> 7) & 0x7F));
    buf.push_back(static_cast<uint8_t>(v & 0x7F));
}

std::vector<uint8_t> buildFakeId3v24WithSyltAndUslt() {
    // SYLT UTF-8 frame: encoding=3, lang="eng", format=2 (ms), type=1 (lyrics), desc="", payload
    std::vector<uint8_t> sylt;
    sylt.push_back(3);   // UTF-8
    sylt.push_back('e'); sylt.push_back('n'); sylt.push_back('g');
    sylt.push_back(2);   // ms
    sylt.push_back(1);   // lyrics
    sylt.push_back(0);   // empty content descriptor
    auto addEvent = [&](std::string_view text, uint32_t ms) {
        sylt.insert(sylt.end(), text.begin(), text.end());
        sylt.push_back(0);
        writeBe32(sylt, ms);
    };
    addEvent("Intro line", 1200);
    addEvent("Second line", 4500);

    std::vector<uint8_t> frame;
    frame.push_back('S'); frame.push_back('Y'); frame.push_back('L'); frame.push_back('T');
    writeSyncSafe(frame, static_cast<uint32_t>(sylt.size()));
    frame.push_back(0); frame.push_back(0);
    frame.insert(frame.end(), sylt.begin(), sylt.end());

    std::vector<uint8_t> id3;
    id3.push_back('I'); id3.push_back('D'); id3.push_back('3');
    id3.push_back(4); id3.push_back(0); id3.push_back(0);   // v2.4.0
    writeSyncSafe(id3, static_cast<uint32_t>(frame.size()));
    id3.insert(id3.end(), frame.begin(), frame.end());
    return id3;
}

std::vector<uint8_t> wrapAtom(std::string_view type, const std::vector<uint8_t>& body) {
    std::vector<uint8_t> atom;
    writeBe32(atom, static_cast<uint32_t>(8 + body.size()));
    atom.insert(atom.end(), type.begin(), type.end());
    atom.insert(atom.end(), body.begin(), body.end());
    return atom;
}

std::vector<uint8_t> buildFakeMp4WithLyr(std::string_view lyricsUtf8) {
    std::vector<uint8_t> dataPayload(8, 0);
    dataPayload[3] = 1; // UTF-8 string
    dataPayload.insert(dataPayload.end(), lyricsUtf8.begin(), lyricsUtf8.end());
    const auto dataAtom = wrapAtom("data", dataPayload);
    const auto lyrAtom = wrapAtom("\xA9" "lyr", dataAtom);
    const auto ilstAtom = wrapAtom("ilst", lyrAtom);
    std::vector<uint8_t> metaBody(4, 0); // FullBox version/flags = 0
    metaBody.insert(metaBody.end(), ilstAtom.begin(), ilstAtom.end());
    const auto metaAtom = wrapAtom("meta", metaBody);
    const auto udtaAtom = wrapAtom("udta", metaAtom);
    return wrapAtom("moov", udtaAtom);
}

void testRichLrcAndSerializeRoundTrip() {
    const std::string elrc =
        "[ti:Midnight Signal]\n"
        "[ar:Synthwave Trio]\n"
        "[00:01.50]<00:01.50>Neon <00:02.00>lights\n"
        "[00:05.00]Simple synced line\n";
    const auto parsed = ot::lyrics::parseRichLrc(elrc, ot::lyrics::kSourceLrclib);
    EXPECT(parsed.has_value());
    EXPECT(parsed->synced);
    EXPECT(parsed->wordSynced);
    EXPECT_EQ(parsed->lines.size(), std::size_t{2});
    EXPECT_EQ(parsed->lines[0].timeMs, int64_t{1500});
    EXPECT_EQ(parsed->lines[0].words.size(), std::size_t{2});
    EXPECT_EQ(parsed->lines[0].words[0].text, std::wstring(L"Neon "));
    EXPECT_EQ(parsed->lines[0].words[1].timeMs, int64_t{2000});

    const std::string serialized = ot::lyrics::serializeRichLrc(*parsed, "Midnight Signal", "Synthwave Trio");
    const auto roundTrip = ot::lyrics::parseRichLrc(serialized);
    EXPECT(roundTrip.has_value());
    EXPECT_EQ(roundTrip->lines.size(), std::size_t{2});
    EXPECT(roundTrip->wordSynced);
    EXPECT_EQ(roundTrip->lines[0].text, std::wstring(L"Neon lights"));

    const auto syncLines = ot::lyrics::toSyncLines(*roundTrip);
    EXPECT_EQ(syncLines.size(), std::size_t{2});
    EXPECT_EQ(syncLines[0].timestampMs.value_or(-1), int64_t{1500});
}

void testTtmlWordTimingDuetsAndBackgroundVocals() {
    const std::string ttml = R"xml(
<tt xmlns="http://www.w3.org/ns/ttml"
    xmlns:ttm="http://www.w3.org/ns/ttml#metadata"
    xmlns:itunes="http://music.apple.com/lyric-ttml-internal"
    itunes:timing="Word" xml:lang="en">
  <body>
    <div>
      <p begin="00:01.000" end="00:04.000" ttm:agent="v1">
        <span begin="00:01.000" end="00:02.000">First</span>
        <span begin="00:02.000" end="00:03.200">word</span>
        <span ttm:role="x-bg"><span begin="00:03.200" end="00:03.900">(echo)</span></span>
      </p>
      <p begin="00:04.500" end="00:07.000" ttm:agent="v2">
        <span begin="00:04.500" end="00:06.500">Second singer</span>
      </p>
    </div>
  </body>
</tt>)xml";
    int durationMs = 0;
    const auto parsed = ot::lyrics::parseTtml(ttml, ot::lyrics::kSourceApple, &durationMs);
    EXPECT(parsed.has_value());
    EXPECT(parsed->synced);
    EXPECT(parsed->wordSynced);
    EXPECT_EQ(parsed->language, std::string("en"));
    EXPECT_EQ(parsed->lines.size(), std::size_t{2});
    EXPECT(parsed->lines[0].voice == ot::lyrics::LyricsVoice::One);
    EXPECT(parsed->lines[1].voice == ot::lyrics::LyricsVoice::Two);
    EXPECT_EQ(parsed->lines[0].text, std::wstring(L"First word"));
    EXPECT_EQ(parsed->lines[0].words.size(), std::size_t{2});
    EXPECT_EQ(parsed->lines[0].bgText, std::wstring(L"echo"));
    EXPECT_EQ(durationMs, 7000);
}

void testKugouKrcNeteaseYrcAndSpotifyJson() {
    const std::string krcPlain = "[ti:Test]\n[1000,2500]<0,500,0>Hel<500,500,0>lo <1000,1500,0>world\n";
    const std::string krcEncrypted = buildFakeKrc(krcPlain);
    EXPECT(!krcEncrypted.empty());
    const auto decrypted = ot::lyrics::decryptKrc(krcEncrypted);
    EXPECT(decrypted.has_value());
    const auto krc = ot::lyrics::parseKrc(*decrypted);
    EXPECT(krc.has_value());
    EXPECT(krc->wordSynced);
    EXPECT_EQ(krc->lines.size(), std::size_t{1});
    EXPECT_EQ(krc->lines[0].timeMs, int64_t{1000});
    EXPECT_EQ(krc->lines[0].endMs, int64_t{3500});
    EXPECT_EQ(krc->lines[0].words.size(), std::size_t{3});
    EXPECT_EQ(krc->lines[0].words[1].timeMs, int64_t{1500});

    const auto yrc = ot::lyrics::parseYrc("[2000,1800](2000,600,0)Ka(2600,600,0)ra(3200,600,0)oke");
    EXPECT(yrc.has_value());
    EXPECT(yrc->wordSynced);
    EXPECT_EQ(yrc->lines.size(), std::size_t{1});
    EXPECT_EQ(yrc->lines[0].text, std::wstring(L"Karaoke"));
    EXPECT_EQ(yrc->lines[0].words.size(), std::size_t{3});

    const std::string spotifyBody = R"json({
      "lyrics": {
        "syncType": "LINE_SYNCED",
        "language": "ja",
        "lines": [
          {"startTimeMs": "1200", "words": "\u3055\u304F\u3089"},
          {"startTimeMs": "3400", "words": "\u266A"}
        ]
      }
    })json";
    const auto sp = ot::lyrics::parseSpotifyLyricsJson(spotifyBody);
    EXPECT(sp.has_value());
    EXPECT(sp->synced);
    EXPECT_EQ(sp->language, std::string("ja"));
    EXPECT_EQ(sp->lines.size(), std::size_t{2});
    EXPECT_EQ(sp->lines[0].timeMs, int64_t{1200});
}

void testLocalId3v2Mp4AndSidecar() {
    const auto id3 = buildFakeId3v24WithSyltAndUslt();
    const auto fromId3 = ot::lyrics::readId3v2Lyrics(id3);
    EXPECT(fromId3.has_value());
    EXPECT(fromId3->synced);
    EXPECT_EQ(fromId3->lines.size(), std::size_t{2});
    EXPECT_EQ(fromId3->lines[0].timeMs, int64_t{1200});
    EXPECT_EQ(fromId3->lines[1].text, std::wstring(L"Second line"));

    const auto mp4 = buildFakeMp4WithLyr("[00:02.00]MP4 synced line\n[00:06.00]Next line");
    const auto fromMp4 = ot::lyrics::readMp4Lyrics(mp4);
    EXPECT(fromMp4.has_value());
    EXPECT(fromMp4->synced);
    EXPECT_EQ(fromMp4->lines.size(), std::size_t{2});
    EXPECT_EQ(fromMp4->lines[0].timeMs, int64_t{2000});

    ScopedTempDir tmp(L"ot_lyrics_sidecar");
    const fs::path audioFile = tmp.path / L"track.mp3";
    const fs::path lrcFile = tmp.path / L"track.lrc";
    {
        std::ofstream a(audioFile, std::ios::binary);
        a << "fake";
    }
    EXPECT(ot::core::writeFileUtf8(lrcFile, "[00:01.00]Sidecar line", false));
    const auto fromSidecar = ot::lyrics::readLocalEmbeddedLyrics(audioFile);
    EXPECT(fromSidecar.has_value());
    EXPECT_EQ(fromSidecar->source, std::string(ot::lyrics::kSourceFile));
    EXPECT_EQ(fromSidecar->lines[0].text, std::wstring(L"Sidecar line"));
}

void testSourceOrderGeniusAndLrclibSearch() {
    const auto order = ot::lyrics::parseSourceOrder("lrclib,-kugou,betterlyrics");
    EXPECT(!order.empty());
    const auto enabledAllDefaults = ot::lyrics::enabledLyricsSources("lrclib,-kugou,betterlyrics");
    EXPECT_EQ(enabledAllDefaults[0], std::string("lrclib"));
    EXPECT(std::find(enabledAllDefaults.begin(), enabledAllDefaults.end(), "kugou") == enabledAllDefaults.end());
    EXPECT(std::find(enabledAllDefaults.begin(), enabledAllDefaults.end(), "netease") == enabledAllDefaults.end());
    const auto enabledExplicit = ot::lyrics::enabledLyricsSources("lrclib,-kugou,-apple,-spotify,-netease,betterlyrics");
    EXPECT_EQ(enabledExplicit.size(), std::size_t{2});
    EXPECT_EQ(enabledExplicit[0], std::string("lrclib"));
    EXPECT_EQ(enabledExplicit[1], std::string("betterlyrics"));
    const std::string formatted = ot::lyrics::formatSourceOrder(order);
    EXPECT(formatted.find("-kugou") != std::string::npos);

    EXPECT(ot::lyrics::looksLikeLyricsQuery(L"walking on a dream tonight under neon"));
    EXPECT(!ot::lyrics::looksLikeLyricsQuery(L"daft punk"));

    const std::string geniusJson = R"json({
      "response": {
        "sections": [
          {
            "type": "lyric",
            "hits": [
              {
                "highlights": [
                  {
                    "property": "lyrics",
                    "value": "Line zero context\nNeon skyline glowing tonight beneath the silver moon\nTail line",
                    "ranges": [{"start": 18, "end": 30}]
                  }
                ],
                "result": {
                  "title": "Neon Skyline",
                  "artist_names": "Synth Artist",
                  "primary_artist": {"name": "Synth Artist"},
                  "song_art_image_thumbnail_url": "https://img.example/art.jpg"
                }
              }
            ]
          }
        ]
      }
    })json";
    auto mockTransport = [&](std::string_view url, const std::vector<std::pair<std::string, std::string>>&)
        -> ot::core::HttpResponse {
        ot::core::HttpResponse resp;
        if (url.find("genius.com/api/search/lyric") != std::string_view::npos) {
            resp.status = 200;
            resp.body = geniusJson;
        } else if (url.find("lrclib.net/api/get/42") != std::string_view::npos) {
            resp.status = 200;
            resp.body = R"json({"id":42,"trackName":"Skyline","artistName":"Synth","duration":200,"syncedLyrics":"[00:02.00]Picked line"})json";
        } else if (url.find("lrclib.net/api/search") != std::string_view::npos) {
            resp.status = 200;
            resp.body = R"json([
              {"id":10,"trackName":"Skyline","artistName":"Synth","duration":120,"plainLyrics":"plain"},
              {"id":42,"trackName":"Skyline","artistName":"Synth","duration":200,"syncedLyrics":"[00:02.00]Picked line"}
            ])json";
        }
        return resp;
    };

    const auto geniusHits = ot::lyrics::searchGeniusLyrics("neon skyline", mockTransport);
    EXPECT(geniusHits.has_value());
    EXPECT_EQ(geniusHits->size(), std::size_t{1});
    if (geniusHits && !geniusHits->empty()) {
        EXPECT_EQ((*geniusHits)[0].title, std::string("Neon Skyline"));
        EXPECT_EQ((*geniusHits)[0].highlights.size(), std::size_t{1});
        const auto snip = ot::lyrics::bestLyricsSnippet(ot::core::toWide((*geniusHits)[0].snippet),
                                                        (*geniusHits)[0].highlights);
        EXPECT(!snip.first.empty() && !snip.second.empty());
    }

    const auto lrcSearch = ot::lyrics::searchLrclib("Skyline Synth", 200, mockTransport);
    EXPECT(lrcSearch.has_value());
    EXPECT_EQ(lrcSearch->size(), std::size_t{2});
    EXPECT_EQ((*lrcSearch)[0].id, int64_t{42});
    EXPECT((*lrcSearch)[0].synced);
}

void testDiskCacheNegativeTtlOffsetsAndRomanization() {
    ScopedTempDir tmp(L"ot_lyrics_cache");
    const fs::path offsetsFile = tmp.path / L"lyrics-offsets.json";
    const fs::path cacheDir = tmp.path / L"cache" / L"lyrics";
    const fs::path romDir = tmp.path / L"cache" / L"rom";

    ot::lyrics::LyricsOffsetStore offsets(offsetsFile);
    offsets.setOffsetMs("yt:song1", 500);
    offsets.setOffsetMs("yt:clamped", 999'999);
    ot::lyrics::LyricsChoice ch;
    ch.kind = ot::lyrics::LyricsChoice::Kind::Lrclib;
    ch.lrclibId = 42;
    offsets.setChoice("yt:pinned", ch);

    ot::lyrics::LyricsOffsetStore reloaded(offsetsFile);
    EXPECT(reloaded.load());
    EXPECT_EQ(reloaded.offsetMs("yt:song1"), 500);
    EXPECT_EQ(reloaded.offsetMs("yt:clamped"), 30'000);
    EXPECT(reloaded.choice("yt:pinned").kind == ot::lyrics::LyricsChoice::Kind::Lrclib);
    EXPECT_EQ(reloaded.choice("yt:pinned").lrclibId, int64_t{42});

    ot::lyrics::LyricsDiskCache diskCache(cacheDir);
    ot::lyrics::RomanizationCache romCache(romDir);

    int httpCalls = 0;
    auto offlineHttp = [&](std::string_view url, const std::vector<std::pair<std::string, std::string>>&)
        -> ot::core::HttpResponse {
        ++httpCalls;
        ot::core::HttpResponse r;
        if (url.find("lrclib.net/api/get?") != std::string_view::npos ||
            url.find("lrclib.net/api/search") != std::string_view::npos) {
            r.status = 200;
            r.body = R"json({"id":77,"trackName":"Sakura","artistName":"Artist","duration":180,"syncedLyrics":"[00:01.00]\u3055\u304F\u3089\n[00:04.00]\u041A\u0438\u0457\u0432"})json";
        } else if (url.find("lrclib.net/api/get/42") != std::string_view::npos) {
            r.status = 200;
            r.body = R"json({"id":42,"trackName":"Pinned","artistName":"A","duration":180,"syncedLyrics":"[00:02.00]Pinned text"})json";
        } else {
            r.status = 404;
        }
        return r;
    };

    ot::lyrics::LyricsQuery q;
    q.cacheKey = "yt:song1";
    q.title = "Sakura";
    q.artist = "Artist";
    q.durationSec = 180;
    q.order = {ot::lyrics::kSourceLrclib};

    const int64_t t0 = 1'700'000'000;
    const auto first = ot::lyrics::fetchOrLoadTrackLyrics(q, diskCache, romCache, reloaded, true, offlineHttp, t0);
    EXPECT(first.found);
    EXPECT(!first.fromCache);
    EXPECT_EQ(first.offsetMs, 500);
    EXPECT_EQ(first.lyrics.lines.size(), std::size_t{2});
    EXPECT(first.lyrics.lines[0].romanized == L"sakura");
    const int callsAfterFirst = httpCalls;
    EXPECT(callsAfterFirst >= 1);

    // Second fetch hits positive disk cache and cached romanization (0 HTTP calls).
    const auto second = ot::lyrics::fetchOrLoadTrackLyrics(q, diskCache, romCache, reloaded, true, offlineHttp, t0 + 10);
    EXPECT(second.found);
    EXPECT(second.fromCache);
    EXPECT_EQ(httpCalls, callsAfterFirst);
    EXPECT(second.lyrics.lines[0].romanized == L"sakura");

    // Negative cache 7-day TTL verification.
    ot::lyrics::LyricsQuery missQuery;
    missQuery.cacheKey = "yt:missing";
    missQuery.title = "MissingSong";
    missQuery.artist = "Nobody";
    missQuery.order = {ot::lyrics::kSourceBetterLyrics};
    int missHttpCalls = 0;
    auto always404 = [&](std::string_view, const std::vector<std::pair<std::string, std::string>>&) {
        ++missHttpCalls;
        ot::core::HttpResponse r;
        r.status = 404;
        return r;
    };
    const auto miss1 = ot::lyrics::fetchOrLoadTrackLyrics(missQuery, diskCache, romCache, reloaded, false, always404, t0);
    EXPECT(!miss1.found);
    const int callsAfterFirstMiss = missHttpCalls;
    EXPECT_EQ(callsAfterFirstMiss, 2);

    const auto missWithinTtl = ot::lyrics::fetchOrLoadTrackLyrics(
        missQuery, diskCache, romCache, reloaded, false, always404, t0 + 3600);
    EXPECT(!missWithinTtl.found);
    EXPECT_EQ(missHttpCalls, callsAfterFirstMiss);

    const auto missAfterTtl = ot::lyrics::fetchOrLoadTrackLyrics(
        missQuery, diskCache, romCache, reloaded, false, always404,
        t0 + ot::lyrics::LyricsDiskCache::kNegativeTtlSec + 10);
    EXPECT(!missAfterTtl.found);
    EXPECT_EQ(missHttpCalls, callsAfterFirstMiss * 2);

    // Pinned LRCLIB override & None choice verification.
    ot::lyrics::LyricsQuery pinnedQ = q;
    pinnedQ.cacheKey = "yt:pinned";
    const auto pinnedRes = ot::lyrics::fetchOrLoadTrackLyrics(pinnedQ, diskCache, romCache, reloaded, false, offlineHttp, t0);
    EXPECT(pinnedRes.found);
    EXPECT_EQ(pinnedRes.lyrics.lines[0].text, std::wstring(L"Pinned text"));

    reloaded.setChoice("yt:song1", {ot::lyrics::LyricsChoice::Kind::None});
    const auto noneRes = ot::lyrics::fetchOrLoadTrackLyrics(q, diskCache, romCache, reloaded, false, offlineHttp, t0);
    EXPECT(!noneRes.found);
    EXPECT(noneRes.noneChosen);
}

void testKaraokeCharProgressAndReduceMotion() {
    ot::lyrics::RichLyrics doc;
    doc.synced = true;
    doc.wordSynced = true;
    ot::lyrics::RichLine line;
    line.timeMs = 1000;
    line.endMs = 3000;
    line.text = L"Hello world";
    line.words = {
        {1000, 2000, L"Hello "},
        {2000, 3000, L"world"},
    };
    doc.lines.push_back(line);

    const float smoothMid = ot::lyrics::karaokeCharProgress(doc, 0, 1500, true);
    EXPECT(smoothMid > 2.0f && smoothMid < 4.5f);

    const float reduceMid = ot::lyrics::karaokeCharProgress(doc, 0, 1500, false);
    EXPECT_EQ(reduceMid, 6.0f);

    const float reduceAfter = ot::lyrics::karaokeCharProgress(doc, 0, 2200, false);
    EXPECT_EQ(reduceAfter, 11.0f);
}

void testLrclibAndGeniusNullableJsonFields() {
    auto transport = [](std::string_view url, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse resp;
        resp.status = 200;
        if (url.find("lrclib.net") != std::string_view::npos) {
            resp.body = R"json([
                {"id": 1, "trackName": "Around the World", "artistName": "Daft Punk",
                 "albumName": null, "duration": null, "instrumental": null,
                 "syncedLyrics": null, "plainLyrics": "Around the world, around the world"},
                {"id": 2, "trackName": "Veridis Quo", "artistName": "Daft Punk",
                 "albumName": "Discovery", "duration": 345.0, "instrumental": true,
                 "syncedLyrics": null, "plainLyrics": null}
            ])json";
        }
        return resp;
    };
    const auto hits = ot::lyrics::searchLrclib("around the world", 0, transport);
    EXPECT(hits.has_value());
    EXPECT_EQ(hits->size(), static_cast<size_t>(2));
    EXPECT_EQ((*hits)[0].title, std::string("Around the World"));
    EXPECT((*hits)[1].instrumental);

    // Regression: NetEase missing "songs" inside "result" must not dereference sj.end(), and transient 500s return Failed.
    ot::lyrics::LyricsQuery regQ;
    regQ.title = "Test Song";
    regQ.artist = "Test Artist";
    regQ.durationSec = 180;
    auto neteaseMissingSongs = [](std::string_view, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse resp;
        resp.status = 200;
        resp.body = R"({"result":{}})";
        return resp;
    };
    const auto ne = ot::lyrics::fetchOnlineProvider("netease", regQ, neteaseMissingSongs);
    EXPECT(ne.status == ot::lyrics::ProviderStatus::NotFound);

    auto transient500 = [](std::string_view, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse resp;
        resp.status = 500;
        return resp;
    };
    const auto bl = ot::lyrics::fetchOnlineProvider("betterlyrics", regQ, transient500);
    EXPECT(bl.status == ot::lyrics::ProviderStatus::Failed);

    const std::string ttmlAttrPrefix = R"(<tt><body><div><p beginfoo="99s" begin="2s" end="4s">Line</p></div></body></tt>)";
    const auto parsedTtml = ot::lyrics::parseTtml(ttmlAttrPrefix, "apple");
    EXPECT(parsedTtml.has_value() && !parsedTtml->lines.empty());
    if (parsedTtml && !parsedTtml->lines.empty()) {
        EXPECT_EQ(parsedTtml->lines.front().timeMs, static_cast<int64_t>(2000));
    }
}

void testBatchH2BoundsAndValidation() {
    // 1. BetterLyrics falls through to 2nd host when 1st host returns empty ttml.
    ot::lyrics::LyricsQuery q;
    q.title = "Track";
    q.artist = "Artist";
    q.durationSec = 180;
    int blCalls = 0;
    auto blTransport = [&](std::string_view, const std::vector<std::pair<std::string, std::string>>&) {
        ++blCalls;
        ot::core::HttpResponse resp;
        resp.status = 200;
        resp.body = (blCalls == 1)
                        ? R"({"ttml":""})"
                        : R"({"ttml":"<tt><body><div><p begin=\"1s\" end=\"3s\">Hello</p></div></body></tt>"})";
        return resp;
    };
    const auto bl = ot::lyrics::fetchOnlineProvider("betterlyrics", q, blTransport);
    EXPECT_EQ(blCalls, 2);
    EXPECT(bl.status == ot::lyrics::ProviderStatus::Found);

    // 2a. NetEase rejects mismatched (score == -1) candidates without downloading them.
    int neMismatchCalls = 0;
    auto neMismatchTransport = [&](std::string_view url, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse resp;
        resp.status = 200;
        if (url.find("cloudsearch") != std::string_view::npos) {
            resp.body = R"({"result":{"songs":[{"id":1,"name":"Other","dt":180000,"ar":[{"name":"X"}]}]}})";
        } else {
            ++neMismatchCalls;
            resp.body = R"({})";
        }
        return resp;
    };
    const auto neMismatch = ot::lyrics::fetchOnlineProvider("netease", q, neMismatchTransport);
    EXPECT_EQ(neMismatchCalls, 0);
    EXPECT(neMismatch.status == ot::lyrics::ProviderStatus::NotFound);

    // 2b. NetEase candidate loop is capped at 5 download attempts for matching candidates.
    int neDlCalls = 0;
    auto neTransport = [&](std::string_view url, const std::vector<std::pair<std::string, std::string>>&) {
        ot::core::HttpResponse resp;
        resp.status = 200;
        if (url.find("cloudsearch") != std::string_view::npos) {
            std::string songs = "[";
            for (int i = 1; i <= 12; ++i) {
                if (i > 1) songs += ",";
                songs += R"({"id":)" + std::to_string(i) + R"(,"name":"Track","dt":180000,"ar":[{"name":"Artist"}]})";
            }
            songs += "]";
            resp.body = R"({"result":{"songs":)" + songs + "}}";
        } else {
            ++neDlCalls;
            resp.body = R"({})";
        }
        return resp;
    };
    const auto ne = ot::lyrics::fetchOnlineProvider("netease", q, neTransport);
    EXPECT_EQ(neDlCalls, 5);
    EXPECT(ne.status == ot::lyrics::ProviderStatus::NotFound);

    // 3. Saturating timestamp math in KRC / YRC prevents int64 overflow wrap.
    const auto krcSat = ot::lyrics::parseKrc("[9223372036854775000,5000]<0,5000,0>Hi");
    EXPECT(krcSat.has_value() && !krcSat->lines.empty());
    if (krcSat && !krcSat->lines.empty()) {
        EXPECT_EQ(krcSat->lines[0].endMs, (std::numeric_limits<int64_t>::max)());
    }
    const auto yrcSat = ot::lyrics::parseYrc("[9223372036854775000,5000](9223372036854775000,5000,0)Hi");
    EXPECT(yrcSat.has_value() && !yrcSat->lines.empty());
    if (yrcSat && !yrcSat->lines.empty()) {
        EXPECT_EQ(yrcSat->lines[0].endMs, (std::numeric_limits<int64_t>::max)());
    }

    // 4. ID3v2.2 and overflowing extended header size are rejected safely.
    std::vector<uint8_t> id3v22{'I', 'D', '3', 2, 0, 0, 0, 0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT(!ot::lyrics::readId3v2Lyrics(id3v22).has_value());
    std::vector<uint8_t> id3ExtOverflow{'I', 'D', '3', 3, 0, 0x40, 0, 0, 0, 10, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0};
    EXPECT(!ot::lyrics::readId3v2Lyrics(id3ExtOverflow).has_value());

    // 5. LyricsDiskCache rejects key mismatch and does not short-circuit exhausted for a new provider.
    ScopedTempDir tmp(L"ot_lyrics_h2");
    ot::lyrics::LyricsDiskCache cache(tmp.path);
    const std::vector<std::string> tried{"lrclib"};
    EXPECT(cache.saveNegative("track:a", tried, /*exhausted=*/true, 1000));
    EXPECT(cache.isSourceKnownNegative("track:a", "lrclib", 1010));
    EXPECT(!cache.isSourceKnownNegative("track:a", "new_provider", 1010));

    const fs::path p = cache.pathForKey("track:b");
    ot::core::writeFileUtf8(
        p, R"({"version":1,"key":"other:track","found":true,"updatedAt":1000,"lyrics":{"lines":[{"timeMs":0,"text":"Wrong"}]}})",
        false);
    EXPECT(!cache.loadPositive("track:b").has_value());
}

} // namespace

int main() {
    testRichLrcAndSerializeRoundTrip();
    testTtmlWordTimingDuetsAndBackgroundVocals();
    testKugouKrcNeteaseYrcAndSpotifyJson();
    testLocalId3v2Mp4AndSidecar();
    testSourceOrderGeniusAndLrclibSearch();
    testDiskCacheNegativeTtlOffsetsAndRomanization();
    testKaraokeCharProgressAndReduceMotion();
    testLrclibAndGeniusNullableJsonFields();
    testBatchH2BoundsAndValidation();
    return ottest::report("lyrics_provider_test");
}
