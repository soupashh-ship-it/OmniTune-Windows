#include "audio/DownloadJob.h"
#include "core/NetworkWatch.h"
#include "core/Settings.h"
#include "core/SponsorBlock.h"
#include "remote/RemoteState.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

static int gFailures = 0;
#define CHECK(expr)                                                                                  \
    do {                                                                                             \
        if (!(expr)) {                                                                               \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #expr "\n";                  \
            ++gFailures;                                                                             \
        }                                                                                            \
    } while (0)

int main() {
    // 1. NetworkWatch lifecycle & synchronous probe
    {
        bool called = false;
        ot::core::NetworkWatch watch([&called](bool) { called = true; });
        (void)ot::core::NetworkWatch::isOnline();
        (void)called;
        // Watch construction/destruction must succeed cleanly without crashing.
        CHECK(true);
    }

    // 2. D7-21 & D6-15 Settings defaults
    const fs::path tmpDir = fs::temp_directory_path() / L"omnitune_wave4a_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    {
        ot::core::Settings settings;
        settings.loadFrom(tmpDir / L"settings.json");
        CHECK(settings.integer("downloadMp3Kbps") == 0);
        CHECK(settings.integer("speechDspTotalSavedMs") == 0);
    }

    // 3. D6-17 + D7-21: Original stream preservation writes .sb.json sidecar when sponsorCuts present
    {
        ot::core::Settings settings;
        settings.loadFrom(tmpDir / L"settings2.json");
        const fs::path srcFile = tmpDir / L"source.webm";
        const fs::path dstFile = tmpDir / L"output.webm";
        {
            std::ofstream out(srcFile, std::ios::binary);
            out << "OggS_dummy_audio_payload";
        }
        ot::audio::downloads::DownloadJobRequest req;
        req.sourcePath = srcFile;
        req.destinationPath = dstFile;
        req.title = "Test Track";
        req.trackDurationMs = 180000;
        req.sponsorCuts.push_back({10000, 25000});
        const auto res = ot::audio::downloads::runDownloadJob(req, settings, nullptr);
        CHECK(res.ok);
        CHECK(!res.transcodedToMp3);
        CHECK(res.bitrateKbps == 0);
        CHECK(fs::exists(dstFile));
        const auto sidecarSegs = ot::core::SponsorBlock::loadSegmentsSidecar(dstFile.wstring());
        CHECK(sidecarSegs.size() == 1);
        if (sidecarSegs.size() == 1) {
            CHECK(sidecarSegs[0].startMs == 10000);
            CHECK(sidecarSegs[0].endMs == 25000);
        }
    }

    // 4. D8-09 Remote lyrics-clock sync payload serialization
    {
        ot::remote::LyricsSyncClock clock;
        clock.positionMs = 45200;
        clock.clockEpochMs = 1700000000000LL;
        clock.lyricOffsetMs = -150;
        clock.activeLineIndex = 7;
        clock.playing = true;
        clock.activeLineText = "Test synced lyric";
        const std::string payload = ot::remote::lyricsSyncJson(clock);
        CHECK(payload.find("45200") != std::string::npos);
        CHECK(payload.find("Test synced lyric") != std::string::npos);
    }

    fs::remove_all(tmpDir, ec);
    if (gFailures == 0) {
        std::cout << "wave4a_test: all checks passed\n";
        return 0;
    }
    std::cerr << "wave4a_test: " << gFailures << " check(s) FAILED\n";
    return 1;
}
