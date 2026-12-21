#include "core/Wave3C2Helpers.h"
#include "remote/RemoteState.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

static void pushLe32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

int main() {
    // 1. D7-13: Dynamic radio-browser.info parseTags() & filter
    {
        const std::string json = R"([
            {"name":"ambient","stationcount":420},
            {"name":"jazz","stationcount":1850},
            {"name":"smooth jazz","stationcount":610},
            {"name":"empty","stationcount":0}
        ])";
        const auto tags = ot::core::parseRadioTagsJson(json);
        CHECK(tags.size() == 3);
        CHECK(tags[0].name == "jazz" && tags[0].stationCount == 1850);
        CHECK(tags[1].name == "smooth jazz");
        const auto filtered = ot::core::filterRadioTags(tags, "JAZZ");
        CHECK(filtered.size() == 2);
        CHECK(filtered[0].name == "jazz");
    }

    // 2. D7-21: Original stream quality preservation default
    {
        ot::core::DownloadQualityPolicy pol{};
        CHECK(pol.preserveOriginalStream);
        CHECK(pol.useAppDataFolder);
        CHECK(ot::core::resolveOriginalStreamExtension("audio/webm; codecs=opus") == L".webm");
        CHECK(ot::core::resolveOriginalStreamExtension("audio/mp4; codecs=mp4a.40.2") == L".m4a");
        CHECK(ot::core::resolveOriginalStreamExtension("audio/ogg") == L".ogg");
    }

    // 3. D7-26: .oga extension, Vorbis/Opus comment reader & extended folder art discovery
    {
        CHECK(ot::core::isSupportedLocalAudioExtension(L".oga"));
        CHECK(ot::core::isSupportedLocalAudioExtension(L".opus"));
        CHECK(ot::core::isSupportedLocalAudioExtension(L".flac"));
        CHECK(!ot::core::isSupportedLocalAudioExtension(L".txt"));

        // Synthetic OpusTags block
        std::vector<uint8_t> opus;
        const char* magic = "OpusTags";
        opus.insert(opus.end(), magic, magic + 8);
        const std::string vendor = "OmniTune";
        pushLe32(opus, static_cast<uint32_t>(vendor.size()));
        opus.insert(opus.end(), vendor.begin(), vendor.end());
        const std::vector<std::string> comments = {"TITLE=So What", "ARTIST=Miles Davis", "ALBUM=Kind of Blue", "GENRE=Jazz"};
        pushLe32(opus, static_cast<uint32_t>(comments.size()));
        for (const auto& c : comments) {
            pushLe32(opus, static_cast<uint32_t>(c.size()));
            opus.insert(opus.end(), c.begin(), c.end());
        }
        const auto meta = ot::core::parseOggVorbisOpusTags(opus);
        CHECK(meta.has_value());
        CHECK(meta->title == "So What" && meta->artist == "Miles Davis" && meta->album == "Kind of Blue" && meta->genre == "Jazz");

        // Extended folder art: portada.webp + sole-image fallback
        const fs::path dir1 = fs::temp_directory_path() / L"ot_w3c2_art_portada";
        const fs::path dir2 = fs::temp_directory_path() / L"ot_w3c2_art_sole";
        std::error_code ec;
        fs::remove_all(dir1, ec);
        fs::remove_all(dir2, ec);
        fs::create_directories(dir1, ec);
        fs::create_directories(dir2, ec);
        { std::ofstream(dir1 / L"portada.webp") << "RIFF"; }
        { std::ofstream(dir2 / L"custom_artwork.png") << "PNG"; }
        const auto a1 = ot::core::findExtendedFolderArt(dir1);
        const auto a2 = ot::core::findExtendedFolderArt(dir2);
        CHECK(a1.has_value() && a1->filename() == L"portada.webp");
        CHECK(a2.has_value() && a2->filename() == L"custom_artwork.png");
        fs::remove_all(dir1, ec);
        fs::remove_all(dir2, ec);
    }

    // 4. D8-03: Shared queue guest attribution & strict monotonic add-order
    {
        ot::core::SharedQueueOrder q;
        const auto a = q.append("t1", "Track One", "Alex");
        const auto b = q.append("t2", "Track Two", "Priya");
        CHECK(a.addSeq == 1 && b.addSeq == 2);
        CHECK(ot::core::SharedQueueOrder::formatGuestAttributionBadge(a.addedBy) == L"Added by Alex");
        // Merge out-of-order remote item with earlier sequence -> strict monotonic sort
        q.mergeRemote({{"t0", "Track Zero", "Sam", 0}, {"t3", "Track Three", "Maya", 5}});
        CHECK(q.items().size() == 4);
        CHECK(q.items()[0].trackId == "t0" && q.items()[1].trackId == "t1" && q.items()[3].trackId == "t3");
    }

    // 5. D8-09: Dedicated remote lyrics-clock sync payload
    {
        ot::remote::LyricsSyncClock clk{};
        clk.positionMs = 45200;
        clk.clockEpochMs = 1766300000000;
        clk.lyricOffsetMs = -150;
        clk.activeLineIndex = 7;
        clk.playing = true;
        clk.activeLineText = "Blue in green";
        const std::string payload = ot::remote::lyricsSyncJson(clk);
        CHECK(payload.find("\"p\":45200") != std::string::npos);
        CHECK(payload.find("\"offsetMs\":-150") != std::string::npos);
        CHECK(payload.find("\"lineIndex\":7") != std::string::npos);
        CHECK(payload.find("\"line\":\"Blue in green\"") != std::string::npos);
    }

    std::puts("wave3c2_test PASSED (all Wave 3C-2 D7/D8 checks green)");
    return 0;
}
