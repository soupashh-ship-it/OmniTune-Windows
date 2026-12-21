#include "core/QueueStore.h"
#include "core/ScrobbleImport.h"

#include <iostream>
#include <string>

static int gFailures = 0;
#define CHECK(expr)                                                                                  \
    do {                                                                                             \
        if (!(expr)) {                                                                               \
            std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " #expr "\n";                  \
            ++gFailures;                                                                             \
        }                                                                                            \
    } while (0)

int main() {
    // 1. QueueSwitcher: moveUpcomingToNewQueue keeps playing track and moves upcoming
    {
        ot::core::QueueStore qs;
        qs.enqueue({"t1", "v1", "Now Playing", "Artist A", "Album A"});
        qs.enqueue({"t2", "v2", "Up Next 1", "Artist B", "Album B"});
        qs.enqueue({"t3", "v3", "Up Next 2", "Artist C", "Album C"});
        CHECK(qs.activeQueue().items.size() == 3);
        CHECK(qs.upcomingItems().size() == 2);

        const int newIdx = qs.moveUpcomingToNewQueue("Party Mix");
        CHECK(newIdx == 1);
        CHECK(qs.queues().size() == 2);
        CHECK(qs.activeIndex() == 1);
        CHECK(qs.activeQueue().name == "Party Mix");
        CHECK(qs.activeQueue().items.size() == 2);
        CHECK(qs.activeQueue().items[0].name == "Up Next 1");
        CHECK(qs.queues()[0].order.size() == 1); // original queue keeps playing track only
        CHECK(qs.renameQueue(1, "Late Night"));
        CHECK(qs.activeQueue().name == "Late Night");
        CHECK(qs.deleteQueue(1));
        CHECK(qs.queues().size() == 1);
    }

    // 2. ScrobbleImport: Last.fm user.getRecentTracks parser (skips nowplaying)
    {
        const std::string lfmJson = R"({
            "recenttracks": {
                "@attr": {"totalPages": "3"},
                "track": [
                    {"name": "Live Track", "artist": {"#text": "Now"}, "@attr": {"nowplaying": "true"}},
                    {"name": "Starlight", "artist": {"#text": "Muse"}, "album": {"#text": "Black Holes"}, "date": {"uts": "1700001000"}},
                    {"name": "Time", "artist": {"#text": "Pink Floyd"}, "album": {"#text": "DSOTM"}, "date": {"uts": "1700000500"}}
                ]
            }
        })";
        int totalPages = 0;
        int64_t newest = 0;
        const auto rows = ot::core::parseLastfmApiPage(lfmJson, &totalPages, &newest);
        CHECK(totalPages == 3);
        CHECK(newest == 1700001000);
        CHECK(rows.size() == 2);
        if (rows.size() == 2) {
            CHECK(rows[0].trackName == "Starlight");
            CHECK(rows[0].artistName == "Muse");
            CHECK(rows[0].source == "lastfm-api");
            CHECK(rows[1].trackName == "Time");
        }
    }

    // 3. ScrobbleImport: ListenBrainz /1/user/<name>/listens parser
    {
        const std::string lbJson = R"({
            "payload": {
                "listens": [
                    {"listened_at": 1700002000, "track_metadata": {"track_name": "Nude", "artist_name": "Radiohead", "release_name": "In Rainbows"}},
                    {"listened_at": 1700001500, "track_metadata": {"track_name": "Reckoner", "artist_name": "Radiohead", "release_name": "In Rainbows"}}
                ]
            }
        })";
        int64_t oldest = 0, newest = 0;
        const auto rows = ot::core::parseListenBrainzApiPage(lbJson, &oldest, &newest);
        CHECK(rows.size() == 2);
        CHECK(oldest == 1700001500);
        CHECK(newest == 1700002000);
        if (rows.size() == 2) {
            CHECK(rows[0].trackName == "Nude");
            CHECK(rows[0].source == "listenbrainz-api");
        }
    }

    if (gFailures == 0) {
        std::cout << "wave4b_test: all checks passed\n";
        return 0;
    }
    std::cerr << "wave4b_test: " << gFailures << " check(s) FAILED\n";
    return 1;
}
