#include "core/ContentFilter.h"
#include "core/NetworkAdapters.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path tempDir() {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (L"omnitune_cf_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

std::string makeBase22(int index) {
    static constexpr char kAlphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    std::string out(22, '0');
    int value = index + 1;
    for (int i = 21; i >= 0 && value > 0; --i) {
        out[static_cast<size_t>(i)] = kAlphabet[value % 62];
        value /= 62;
    }
    return out;
}

std::string makeSyntheticCsv(int count) {
    std::string csv = "artist,id\n";
    for (int i = 0; i < count; ++i)
        csv += "SynthArtist" + std::to_string(i) + "," + makeBase22(i + 100) + "\n";
    return csv;
}

} // namespace

int main() {
    using namespace ot::core;

    // 1. Spotify ID extraction & Turkish/diacritic folding.
    EXPECT_EQ(spotifyArtistId("spotify:artist:4uLU6hMCjMI75M1A2tKUQC"), std::string("4uLU6hMCjMI75M1A2tKUQC"));
    EXPECT_EQ(spotifyArtistId("https://open.spotify.com/intl-tr/artist/4uLU6hMCjMI75M1A2tKUQC?si=xyz"),
              std::string("4uLU6hMCjMI75M1A2tKUQC"));
    EXPECT_EQ(spotifyArtistId("4uLU6hMCjMI75M1A2tKUQC"), std::string("4uLU6hMCjMI75M1A2tKUQC"));
    EXPECT_EQ(spotifyArtistId("too-short"), std::string(""));
    EXPECT_EQ(foldArtistName("  İstanbul   Börte\u00C7in  "), std::string("istanbul bortecin"));
    EXPECT_EQ(foldArtistName("IŞIK"), std::string("isik"));

    // 2. CSV parsing (headers, quotes, unquoted commas, shared names excluded from weakNames, short names excluded).
    const std::string id1 = "1111111111111111111111";
    const std::string id2 = "2222222222222222222222";
    const std::string id3 = "3333333333333333333333";
    const std::string id4 = "4444444444444444444444";
    const std::string id5 = "5555555555555555555555";
    const std::string csv = "\xEF\xBB\xBF"
                            "artist,spotify_id\n"
                            "\"Bot \"\"One\"\", LLC\",spotify:artist:" + id1 + "\n"
                            "Plain, Unquoted, Name,https://open.spotify.com/artist/" + id2 + "?si=1\n"
                            "Shared Name," + id3 + "\n"
                            "Shared Name," + id4 + "\n"
                            "AI," + id5 + "\n";
    size_t skipped = 99;
    const AiList parsedCsv = parseAiList(csv, &skipped);
    EXPECT_EQ(skipped, size_t{0});
    EXPECT_EQ(parsedCsv.entries, size_t{5});
    EXPECT(parsedCsv.hasId(id1));
    EXPECT(parsedCsv.hasId(id2));
    EXPECT(parsedCsv.hasWeakName("bot \"one\", llc"));
    EXPECT(parsedCsv.hasWeakName("plain, unquoted, name"));
    EXPECT(!parsedCsv.hasWeakName("shared name"));   // shared by 2 IDs => ambiguous
    EXPECT(!parsedCsv.hasWeakName("ai"));            // < 3 codepoints => excluded

    // 3. JSON list formats (Spicetify trashbin object map + loved.music array of objects + name-only row).
    const std::string trashJson =
        "{\"artists\":{\"spotify:artist:" + id1 + "\":true,\"spotify:artist:" + id2 + "\":false}}";
    const AiList parsedMap = parseAiList(trashJson);
    EXPECT_EQ(parsedMap.entries, size_t{1});
    EXPECT(parsedMap.hasId(id1));
    EXPECT(!parsedMap.hasId(id2));

    const std::string lovedJson =
        "{\"artists\":[{\"name\":\"Dreamy Waves\",\"spotify\":{\"artistId\":\"" + id3 +
        "\"}},{\"name\":\"No Id Synthetic\",\"id\":\"\"}]}";
    const AiList parsedLoved = parseAiList(lovedJson);
    EXPECT_EQ(parsedLoved.entries, size_t{2});
    EXPECT(parsedLoved.hasId(id3));
    EXPECT(parsedLoved.hasWeakName("dreamy waves"));
    EXPECT(parsedLoved.hasNameOnly("no id synthetic"));

    // 4. Refresh cadence & truncation safety thresholds.
    AiListMeta emptyMeta;
    EXPECT(aiRefreshDue(emptyMeta, 1'000'000));
    AiListMeta recentFail;
    recentFail.checkedAt = 1'000'000;
    EXPECT(!aiRefreshDue(recentFail, 1'000'000 + 60));
    EXPECT(aiRefreshDue(recentFail, 1'000'000 + kAiRetryAfterSec));
    AiListMeta freshCopy;
    freshCopy.fetchedAt = 1'000'000;
    freshCopy.checkedAt = 1'000'000;
    freshCopy.entries = 200;
    EXPECT(!aiRefreshDue(freshCopy, 1'000'000 + kAiRefreshEverySec - 10));
    EXPECT(aiRefreshDue(freshCopy, 1'000'000 + kAiRefreshEverySec));

    AiList smallList = parseAiList(makeSyntheticCsv(49));
    EXPECT(!acceptableAiList(smallList, 0));
    AiList largeEnough = parseAiList(makeSyntheticCsv(50));
    EXPECT(acceptableAiList(largeEnough, 200));    // 50 >= 200 / 4
    EXPECT(!acceptableAiList(largeEnough, 201));   // 50 < 201 / 4

    // 5. Store persistence, corrupt JSON recovery, user corrections overriding list, mocked network fetch (fallback +
    //    304 + truncation guard).
    const fs::path root = tempDir();
    const fs::path listFile = root / L"cache" / L"ai-artists.txt";
    const fs::path metaFile = root / L"cache" / L"ai-artists.json";
    const fs::path corrFile = root / L"content-filters.json";

    EXPECT(writeFileUtf8(corrFile, "{not valid json", true));
    ContentFilterStore store(listFile, metaFile, corrFile);
    store.load();
    EXPECT(store.damaged());

    // Primary fails 503, secondary (loved.music) succeeds with 60 entries & ETag.
    int calls = 0;
    const std::string initialBody = makeSyntheticCsv(60);
    const AiFetchResult r1 = store.refresh(true, 100'000, [&](const std::string& url, const std::string&) {
        ++calls;
        if (url.find("CennoxX") != std::string::npos) return AiHttpAnswer{503, "", "", ""};
        return AiHttpAnswer{200, initialBody, "\"v1\"", ""};
    });
    EXPECT_EQ(calls, 2);
    EXPECT(r1.kind == AiFetchResult::Kind::Updated);
    EXPECT_EQ(store.listEntryCount(), size_t{60});
    EXPECT_EQ(store.meta().source, std::string("loved.music"));
    EXPECT_EQ(store.meta().etag, std::string("\"v1\""));

    // Reload from disk without network: exact cached list and metadata restored.
    ContentFilterStore reloaded(listFile, metaFile, corrFile);
    reloaded.load();
    EXPECT_EQ(reloaded.listEntryCount(), size_t{60});
    EXPECT_EQ(reloaded.meta().etag, std::string("\"v1\""));

    // 304 Not Modified preserves cached copy and extends fetchedAt.
    std::string sentIfNoneMatch;
    const AiFetchResult r2 = reloaded.refresh(true, 100'000 + kAiRefreshEverySec + 10,
                                              [&](const std::string& url, const std::string& inm) {
        if (url.find("CennoxX") != std::string::npos) return AiHttpAnswer{500, "", "", ""};
        sentIfNoneMatch = inm;
        return AiHttpAnswer{304, "", "", ""};
    });
    EXPECT_EQ(sentIfNoneMatch, std::string("\"v1\""));
    EXPECT(r2.kind == AiFetchResult::Kind::Unchanged);
    EXPECT_EQ(reloaded.listEntryCount(), size_t{60});

    // Truncated answer (< 50 entries) fails and keeps old 60-entry copy intact.
    const AiFetchResult r3 = reloaded.refresh(true, 200'000 + kAiRefreshEverySec,
                                              [&](const std::string&, const std::string&) {
        return AiHttpAnswer{200, "artist,id\nTiny," + makeBase22(999) + "\n", "\"tiny\"", ""};
    });
    EXPECT(r3.kind == AiFetchResult::Kind::Failed);
    EXPECT_EQ(reloaded.listEntryCount(), size_t{60});
    EXPECT(!reloaded.meta().error.empty());

    // Verdicts & corrections.
    const std::string listedId = makeBase22(105);
    const ArtistRef listedSpotify{"spotify:artist:" + listedId, "SynthArtist5"};
    const ArtistRef listedYt{"UC_yt_channel", "SynthArtist5"};
    EXPECT(reloaded.verdict(listedSpotify) == AiVerdict::Listed);
    EXPECT(reloaded.verdict(listedYt) == AiVerdict::Name);

    reloaded.setPolicy({AiMode::Mark, false});
    EXPECT(reloaded.shouldMarkArtist(listedSpotify));
    EXPECT(!reloaded.shouldMarkArtist(listedYt));   // weak name alone never marks badge
    EXPECT(reloaded.setCorrection(listedSpotify, false, 123456));
    EXPECT(reloaded.verdict(listedSpotify) == AiVerdict::MarkedNotAi);
    EXPECT(!reloaded.shouldMarkArtist(listedSpotify));
    EXPECT(reloaded.setCorrection(listedSpotify, std::nullopt));
    EXPECT(reloaded.verdict(listedSpotify) == AiVerdict::Listed);

    // 6. Pure LAN adapter scoring & safe live enumeration check.
    AdapterKind kind = AdapterKind::Other;
    bool isVirt = true;
    const int wifiScore = scoreLanAdapter("Wi-Fi", "Intel(R) Wi-Fi 6E", 71, true, 0xC0A8010Au, &kind, &isVirt);
    EXPECT(kind == AdapterKind::Wifi);
    EXPECT(!isVirt);
    EXPECT_EQ(wifiScore, 80);   // +30 Wi-Fi +40 GW +10 RFC1918
    const int vethScore = scoreLanAdapter("vEthernet (WSL)", "Hyper-V Virtual Ethernet", 6, false, 0xAC100001u, &kind, &isVirt);
    EXPECT(isVirt);
    EXPECT(vethScore < 0);

    for (const LanAdapterInfo& info : listLanAdapters()) {
        EXPECT(!info.ip.empty());
        EXPECT(info.ip.rfind("127.", 0) != 0);
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    return ottest::report("content_filter_test");
}
