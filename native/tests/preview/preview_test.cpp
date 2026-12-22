#include "TestHarness.h"

#include "audio/MixGains.h"
#include "audio/PreviewSession.h"
#include "audio/TrackPreview.h"

#include <cmath>
#include <vector>

namespace {

using namespace ot::audio::preview;

struct FakePort final : Port {
    std::string playingId;
    bool allowPreview = true;
    bool allowLookup = true;
    bool allowStart = true;
    std::vector<uint64_t> startedIds;
    std::vector<uint64_t> stoppedIds;
    std::vector<std::string> lookupKeys;

    std::string currentTrackId() const override { return playingId; }
    bool canPreview(const PreviewTrack& t) const override { return allowPreview && t.playable; }
    bool lookup(uint64_t, const Collection& c) override {
        if (!allowLookup) return false;
        lookupKeys.push_back(c.key());
        return true;
    }
    bool start(uint64_t id, const PreviewTrack&) override {
        if (!allowStart) return false;
        startedIds.push_back(id);
        return true;
    }
    void stop(uint64_t id) override { stoppedIds.push_back(id); }
};

void testTransitionsAndCollectionLookup() {
    FakePort port;
    Session s(port);
    EXPECT_EQ(parseMode("menu"), Mode::Menu);
    EXPECT_EQ(parseMode("off"), Mode::Off);
    EXPECT_EQ(parseMode("unknown"), Mode::Hold);

    Target col;
    col.collection = {Collection::Kind::Album, "alb:1"};
    EXPECT(s.begin(col, Trigger::Hold, 100.0));
    EXPECT_EQ(s.phase(), Phase::Looking);
    const uint64_t id1 = s.id();
    EXPECT_EQ(port.lookupKeys.size(), static_cast<std::size_t>(1));

    PreviewTrack song{"yt:abc", "abc", "Song A", "Artist", "Album", L"", 200'000, true};
    s.found(id1, song, 250.0);
    EXPECT_EQ(s.phase(), Phase::Resolving);
    EXPECT_EQ(port.startedIds.size(), static_cast<std::size_t>(1));

    s.audioStarted(id1, 500.0);
    EXPECT_EQ(s.phase(), Phase::Playing);
    EXPECT(s.progress(10'500.0) > 0.49f && s.progress(10'500.0) < 0.51f);

    // 20-second limit stops preview cleanly.
    s.tick(20'500.0);
    EXPECT_EQ(s.phase(), Phase::Idle);
    EXPECT_EQ(port.stoppedIds.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(port.stoppedIds[0], id1);

    // Second preview of same album hits cache (no extra lookup).
    EXPECT(s.begin(col, Trigger::Menu, 25'000.0));
    EXPECT_EQ(port.lookupKeys.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(s.phase(), Phase::Resolving);
    EXPECT(s.escape());
    EXPECT_EQ(s.phase(), Phase::Idle);
}

void testRapidSwitchCancellationAndHints() {
    FakePort port;
    Session s(port);
    PreviewTrack a{"yt:aaa", "aaa", "A", "X", "", L"", 180'000, true};
    PreviewTrack b{"yt:bbb", "bbb", "B", "Y", "", L"", 180'000, true};

    EXPECT(s.begin(songTarget(a), Trigger::Menu, 0.0));
    const uint64_t idA = s.id();
    EXPECT_EQ(s.phase(), Phase::Resolving);

    // Rapid switch to B stops A immediately and ignores stale audioStarted(idA).
    EXPECT(s.begin(songTarget(b), Trigger::Menu, 100.0));
    const uint64_t idB = s.id();
    EXPECT_EQ(port.stoppedIds.size(), static_cast<std::size_t>(1));
    EXPECT_EQ(port.stoppedIds[0], idA);
    s.audioStarted(idA, 200.0);
    EXPECT_EQ(s.phase(), Phase::Resolving);
    s.audioStarted(idB, 250.0);
    EXPECT_EQ(s.phase(), Phase::Playing);
    EXPECT_EQ(s.song()->id, std::string("yt:bbb"));

    // Hold mode release stops held preview immediately; menu preview ignores release.
    s.release(300.0);
    EXPECT_EQ(s.phase(), Phase::Playing);
    s.mode = Mode::Off;
    EXPECT(!s.begin(songTarget(a), Trigger::Menu, 400.0));
    s.mode = Mode::Menu;
    EXPECT(!s.begin(songTarget(a), Trigger::Hold, 400.0));

    // Currently playing track produces AlreadyPlaying hint and expires after kHintMs.
    port.playingId = "yt:aaa";
    EXPECT(s.begin(songTarget(a), Trigger::Menu, 500.0));
    EXPECT_EQ(s.phase(), Phase::Hint);
    EXPECT_EQ(s.hint(), Hint::AlreadyPlaying);
    s.tick(500.0 + kHintMs + 1.0);
    EXPECT_EQ(s.phase(), Phase::Idle);
}

void testStartPointTimeoutAndDuckingGains() {
    EXPECT_EQ(startPoint(25'000), int64_t{0});
    const int64_t normal = startPoint(200'000);
    EXPECT(normal >= 60'000 && normal <= 80'000);
    const int64_t dodged = startPoint(200'000, {{65'000, 90'000}});
    EXPECT(dodged >= 90'000);

    const auto idleGains = ot::audio::previewGains(false, 1.0f);
    const auto activeGains = ot::audio::previewGains(true, 1.0f);
    EXPECT(std::abs(idleGains.duckedMain - 1.0f) < 0.001f);
    EXPECT(activeGains.duckedMain < 0.5f);
    EXPECT(activeGains.preview > 0.5f);

    FakePort port;
    Session s(port);
    PreviewTrack slow{"yt:slow", "slow", "Slow", "Artist", "", L"", 180'000, true};
    EXPECT(s.begin(songTarget(slow), Trigger::Key, 0.0));
    s.tick(kResolveTimeoutMs + 10.0);
    EXPECT_EQ(s.phase(), Phase::Hint);
    EXPECT_EQ(s.hint(), Hint::Failed);
}

} // namespace

int main() {
    testTransitionsAndCollectionLookup();
    testRapidSwitchCancellationAndHints();
    testStartPointTimeoutAndDuckingGains();
    return ottest::report("preview_test");
}
