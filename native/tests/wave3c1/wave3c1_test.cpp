#include "core/Log.h"
#include "core/SponsorBlock.h"
#include "core/Util.h"
#include "core/Wave3CHelpers.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        if (!(cond)) {                                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
            return 1;                                                                                 \
        }                                                                                             \
    } while (0)

int main() {
    // 1. D10-10: Atomic SafeFile write + .old rolling backup + MonotonicSaveGate
    {
        const fs::path dir = fs::temp_directory_path() / L"ot_wave3c1_safefile_test";
        std::error_code ec;
        fs::remove_all(dir, ec);
        const fs::path target = dir / L"state.json";
        CHECK(ot::core::writeFileUtf8(target, "{\"v\":1}", true));
        CHECK(ot::core::readFileUtf8(target) == std::optional<std::string>("{\"v\":1}"));
        CHECK(ot::core::writeFileUtf8(target, "{\"v\":2}", true));
        CHECK(ot::core::readFileUtf8(target) == std::optional<std::string>("{\"v\":2}"));
        const fs::path oldBak = target.wstring() + L".old";
        CHECK(fs::exists(oldBak, ec));
        CHECK(ot::core::readFileUtf8(oldBak) == std::optional<std::string>("{\"v\":1}"));
        fs::remove_all(dir, ec);

        ot::core::MonotonicSaveGate gate;
        const uint64_t t1 = gate.nextTicket();
        const uint64_t t2 = gate.nextTicket();
        CHECK(!gate.isCurrent(t1));
        CHECK(gate.isCurrent(t2));
        CHECK(gate.tryCommit(t2));
        CHECK(!gate.tryCommit(t1)); // stale save rejected
        CHECK(gate.committed() == t2);
    }

    // 2. D10-11: Log::debug & Log::crashFlush
    {
        ot::core::Log::debug("Wave3C1", "debug level smoke test");
        ot::core::Log::crashFlush();
        CHECK(!ot::core::Log::currentLogPath().empty());
    }

    // 3. D5-02: Lyrics source parse, WORD/LINE badges, toggle, reorder, serialize, reset
    {
        auto list = ot::core::parseLyricsSourcesCsv(ot::core::defaultLyricsSourcesCsv());
        CHECK(list.size() == 6);
        CHECK(list[0].id == "betterlyrics" && list[0].enabled && list[0].wordSynced);
        CHECK(list[2].id == "lrclib" && list[2].enabled && !list[2].wordSynced);
        CHECK(list[5].id == "netease" && !list[5].enabled && list[5].wordSynced);

        CHECK(ot::core::toggleLyricsSource(list, "netease"));
        CHECK(list[5].enabled);
        CHECK(ot::core::moveLyricsSourceUp(list, 2)); // lrclib -> index 1
        CHECK(list[1].id == "lrclib");
        CHECK(ot::core::moveLyricsSourceDown(list, 1)); // lrclib -> index 2
        CHECK(list[2].id == "lrclib");

        const std::string csv = ot::core::serializeLyricsSourcesCsv(list);
        CHECK(csv.find("-netease") == std::string::npos);
        CHECK(csv.find("netease") != std::string::npos);
    }

    // 4. D5-04: LRCLIB SHA-256 PoW solver + verifier + JSON payload
    {
        // Target with 1 leading zero byte (fast deterministic test: ~256 iterations expected)
        const std::string targetHex = "00ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
        const auto sol = ot::core::solveLrclibPow("test-prefix", targetHex, 200'000);
        CHECK(sol.solved);
        CHECK(ot::core::verifyLrclibPow("test-prefix", sol.nonce, targetHex));
        CHECK(sol.token == "test-prefix:" + std::to_string(sol.nonce));

        ot::core::LrclibPublishRequest req{};
        req.trackName = "So What";
        req.artistName = "Miles Davis";
        req.albumName = "Kind of Blue";
        req.durationSec = 562;
        req.plainLyrics = "Instrumental";
        req.syncedLyrics = "[00:00.00] Instrumental";
        const std::string json = ot::core::buildLrclibPublishJson(req);
        CHECK(json.find("\"trackName\":\"So What\"") != std::string::npos);
        CHECK(json.find("\"duration\":562") != std::string::npos);
    }

    // 5. D6-13 & D6-15: Exclusive audio status & SpeechDsp saved-time formatting
    {
        ot::core::AudioOutputStatusInfo info{};
        info.deviceName = L"DAC Out";
        info.exclusiveRequested = true;
        info.exclusiveActive = true;
        info.sampleRateHz = 96000;
        info.bitDepth = 24;
        const std::wstring s = ot::core::formatExclusiveAudioStatus(info);
        CHECK(s.find(L"Exclusive active") != std::wstring::npos);
        CHECK(s.find(L"96.0 kHz / 24-bit") != std::wstring::npos);

        const std::wstring saved = ot::core::formatSpeechSavedTime(3'725'000); // 1h 2m 5s
        CHECK(saved.find(L"1h 2m 5s") != std::wstring::npos);
    }

    // 6. D6-17: SponsorBlock offline .sb.json sidecar save/load + offline skip
    {
        const fs::path dir = fs::temp_directory_path() / L"ot_wave3c1_sb_test";
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        const fs::path media = dir / L"track.m4a";
        std::vector<ot::core::SponsorBlock::Segment> segs{
            {15000, 42000, "music_offtopic", 240000},
            {50000, 62000, "cat\"\\quoted", 240000},
        };
        CHECK(ot::core::SponsorBlock::saveSegmentsSidecar(media.wstring(), segs));
        const auto loaded = ot::core::SponsorBlock::loadSegmentsSidecar(media.wstring());
        CHECK(loaded.size() == 2);
        CHECK(loaded[0].startMs == 15000 && loaded[0].endMs == 42000 && loaded[0].category == "music_offtopic");
        CHECK(loaded[1].startMs == 50000 && loaded[1].endMs == 62000 && loaded[1].category == "cat\"\\quoted");

        ot::core::SponsorBlock sb;
        sb.setEnabled(true);
        CHECK(sb.setVideoOrOffline("vid_offline", media.wstring(), 240000));
        const auto target = sb.check(18000);
        CHECK(target.has_value() && *target == 42000);
        fs::remove_all(dir, ec);
    }

    std::puts("wave3c1_test PASSED (all Wave 3C-1 D10/D5/D6 checks green)");
    return 0;
}
