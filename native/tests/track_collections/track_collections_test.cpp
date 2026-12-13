#include "TestHarness.h"
#include "core/QueueStore.h"
#include "core/SnoozeStore.h"
#include "core/TrackColumns.h"
#include "core/Util.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ot::core;

namespace {

fs::path tempRoot() {
    wchar_t base[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, base);
    fs::path dir = fs::path(base) / (L"omnitune_col_test_" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void testTrackColumnsParsingLayoutAndFilters() {
    EXPECT(parseTrackColumns("") == TrackColumn::Default);
    EXPECT(parseTrackColumns("-") == TrackColumn::None);
    EXPECT_EQ(serializeTrackColumns(TrackColumn::Default), std::string(""));
    EXPECT_EQ(serializeTrackColumns(TrackColumn::None), std::string("-"));

    const TrackColumn custom = parseTrackColumns("album, bpm , KEY , unknown");
    EXPECT(hasTrackColumn(custom, TrackColumn::Album));
    EXPECT(hasTrackColumn(custom, TrackColumn::Bpm));
    EXPECT(hasTrackColumn(custom, TrackColumn::Key));
    EXPECT(!hasTrackColumn(custom, TrackColumn::Plays));
    EXPECT_EQ(serializeTrackColumns(custom), std::string("album,bpm,key"));

    // Progressive collapse order: Plays -> Key -> Bpm -> Year -> Added -> Album -> Queue.
    const auto wide = computeTrackColumnLayout(1200.0, TrackColumn::All, true, false);
    EXPECT(wide.showAlbum && wide.showAdded && wide.showYear && wide.showPlays && wide.showBpm && wide.showKey);
    const auto medium = computeTrackColumnLayout(700.0, TrackColumn::All, true, false);
    EXPECT(!medium.showPlays);
    EXPECT(medium.showAlbum);
    const auto narrow = computeTrackColumnLayout(360.0, TrackColumn::All, true, true);
    EXPECT(!narrow.showAlbum && !narrow.showQueueButton);

    std::optional<std::pair<double, double>> bpm;
    std::string genre;
    EXPECT_EQ(extractSearchFilters(R"(bpm:95-128 genre:"synth pop" midnight  drive)", bpm, genre),
              std::string("midnight drive"));
    EXPECT(bpm.has_value() && bpm->first == 95.0 && bpm->second == 128.0);
    EXPECT_EQ(genre, std::string("synth pop"));

    EXPECT_EQ(extractSearchFilters("bpm:>140 energy", bpm, genre), std::string("energy"));
    EXPECT(bpm.has_value() && bpm->first == 140.5 && bpm->second == 999.0);
    EXPECT_EQ(extractSearchFilters("bpm:<90 calm", bpm, genre), std::string("calm"));
    EXPECT(bpm.has_value() && bpm->first == 1.0 && bpm->second == 89.5);
}

void testSnoozeStoreBomExpiryAndPersistence() {
    const fs::path root = tempRoot();
    const fs::path mapFile = root / L"snooze.json";
    const fs::path entFile = root / L"snoozed.json";

    SnoozeStore store;
    EXPECT(store.loadFromFiles(mapFile, entFile));
    const int64_t now = 1'700'000'000LL;
    store.snooze({"tr1", "Night", "Artist", "Artist", 180'000, now, 0}, 30, now);
    store.snooze({"tr2", "Day", "Artist", "Artist", 120'000, now, 0}, 1, now);
    EXPECT(store.isSnoozed("tr1", now + 10));
    EXPECT(store.isSnoozed("tr2", now + 10));
    EXPECT(!store.isSnoozed("tr2", now + 2 * 86400LL));   // expired after 1 day
    EXPECT(store.save());

    // UTF-8 BOM output check.
    std::ifstream in(mapFile, std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT(raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
           static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF);

    store.unsnooze("tr1");
    EXPECT(!store.isSnoozed("tr1", now));

    std::error_code ec;
    fs::remove_all(root, ec);
}

void testQueueStorePersistenceAndCloudInvariant() {
    const fs::path root = tempRoot();
    const fs::path qFile = root / L"queues.json";

    QueueStore qs;
    EXPECT(qs.load(qFile));
    EXPECT_EQ(qs.queues().size(), size_t{1});

    QueueItem localTrack{"loc1", "", "Local Flac", "Artist", "Alb", "C:\\Music\\a.flac", "", "", 200'000};
    QueueItem cloudTrack{"spotify:track:xyz", "vid123", "Cloud Song", "Band", "EP", "", "https://i.scdn.co/a.jpg", "alice", 190'000, 122.5, "8A"};
    EXPECT(localTrack.isLocallyPlayable());
    EXPECT(!cloudTrack.isLocallyPlayable());

    qs.enqueue(localTrack);
    qs.enqueue(cloudTrack);
    QueueItem nextTrack{"loc2", "", "Up Next", "Singer", "LP", "C:\\Music\\b.mp3", "", "", 150'000};
    qs.playNext(nextTrack);
    EXPECT_EQ(qs.activeQueue().order.size(), size_t{3});
    EXPECT_EQ(qs.activeQueue().items[static_cast<size_t>(qs.activeQueue().order[1])].name, std::string("Up Next"));

    EXPECT(qs.moveOrderItem(2, 1));
    EXPECT_EQ(qs.activeQueue().items[static_cast<size_t>(qs.activeQueue().order[1])].name, std::string("Cloud Song"));
    EXPECT(qs.save(qFile));

    QueueStore reloaded;
    EXPECT(reloaded.load(qFile));
    EXPECT_EQ(reloaded.activeQueue().items.size(), size_t{3});
    EXPECT(!reloaded.activeQueue().items[1].isLocallyPlayable());   // cloud invariant survives disk round-trip

    reloaded.clearUpcoming();
    EXPECT_EQ(reloaded.activeQueue().items.size(), size_t{1});
    EXPECT(reloaded.createQueue("Workout") == 1);
    EXPECT_EQ(reloaded.queues().size(), size_t{2});
    EXPECT(reloaded.deleteQueue(1));
    EXPECT_EQ(reloaded.queues().size(), size_t{1});

    std::error_code ec;
    fs::remove_all(root, ec);
}

} // namespace

int main() {
    testTrackColumnsParsingLayoutAndFilters();
    testSnoozeStoreBomExpiryAndPersistence();
    testQueueStorePersistenceAndCloudInvariant();
    return ottest::report("track_collections_test");
}
