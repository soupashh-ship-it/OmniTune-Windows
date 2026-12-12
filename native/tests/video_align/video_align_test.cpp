#include "video/VideoSync.h"
#include "TestHarness.h"

#include <array>
#include <cstdint>
#include <vector>

namespace {

void testTimeMapInterpolationAndValidation() {
    ot::video::TimeMap map;
    const std::array<ot::video::TimeAnchor, 3> anchors{{{0, 0}, {1'000, 1'000}, {2'000, 2'500}}};
    EXPECT(map.setAnchors(anchors));
    EXPECT_EQ(map.toTarget(500), static_cast<int64_t>(500));
    EXPECT_EQ(map.toTarget(1'500), static_cast<int64_t>(1'750));
    EXPECT_EQ(map.toSource(1'750), static_cast<int64_t>(1'500));
    EXPECT_EQ(map.toTarget(2'500), static_cast<int64_t>(3'250));
    const std::array<ot::video::TimeAnchor, 2> invalid{{{0, 0}, {0, 500}}};
    EXPECT(!map.setAnchors(invalid));
    EXPECT_EQ(map.toTarget(1'500), static_cast<int64_t>(1'750));
}

void testCrossCorrelationFindsPositiveAndNegativeOffsets() {
    constexpr std::size_t size = 4'096;
    std::vector<float> reference(size);
    uint32_t noise = 0x9182ABCD;
    for (auto& sample : reference) {
        noise ^= noise << 13;
        noise ^= noise >> 17;
        noise ^= noise << 5;
        sample = static_cast<float>(static_cast<int32_t>(noise)) / 2'147'483'648.0f;
    }

    constexpr int delay = 137;
    std::vector<float> delayed(size, 0.0f);
    for (std::size_t i = delay; i < size; ++i) delayed[i] = reference[i - delay];
    const auto late = ot::video::estimateAudioOffset(reference, delayed, 1'000, 300);
    EXPECT(late.valid);
    EXPECT_EQ(late.candidateOffsetMs, static_cast<int64_t>(delay));
    EXPECT(late.confidence > 0.99f);

    constexpr int earlyBy = 89;
    std::vector<float> early(size, 0.0f);
    for (std::size_t i = 0; i + earlyBy < size; ++i) early[i] = reference[i + earlyBy];
    const auto earlyResult = ot::video::estimateAudioOffset(reference, early, 1'000, 300);
    EXPECT(earlyResult.valid);
    EXPECT_EQ(earlyResult.candidateOffsetMs, static_cast<int64_t>(-earlyBy));
    EXPECT(!ot::video::estimateAudioOffset(reference, delayed, 0, 300).valid);
}

void testSponsorAwareSyncAndPlaybackRate() {
    ot::video::SyncScheduler scheduler;
    ot::video::TimeMap map;
    const std::array<ot::video::TimeAnchor, 2> anchors{{{0, 0}, {10'000, 10'000}}};
    EXPECT(map.setAnchors(anchors));
    scheduler.setTimeMap(map);
    scheduler.setVideoMinusAudioOffsetMs(100);
    const std::array<ot::video::SponsorCut, 2> cuts{{{2'000, 3'000}, {6'000, 6'500}}};
    EXPECT(scheduler.setSponsorCuts(cuts));
    EXPECT_EQ(scheduler.targetVideoTimeMs(1'500), static_cast<int64_t>(1'400));
    EXPECT_EQ(scheduler.targetVideoTimeMs(2'000), static_cast<int64_t>(2'900));
    EXPECT_EQ(scheduler.targetVideoTimeMs(4'000), static_cast<int64_t>(5'400));
    EXPECT_EQ(scheduler.targetVideoTimeMs(5'000), static_cast<int64_t>(6'400));
    EXPECT_EQ(scheduler.targetVideoTimeMs(7'000), static_cast<int64_t>(8'400));
    const std::array<ot::video::SponsorCut, 2> overlap{{{1'000, 2'000}, {1'500, 2'500}}};
    EXPECT(!scheduler.setSponsorCuts(overlap));
    EXPECT_EQ(scheduler.targetVideoTimeMs(4'000), static_cast<int64_t>(5'400));
    scheduler.setPlaybackRate(1.25);
    EXPECT_EQ(scheduler.wallClockDeltaToMediaMs(500), static_cast<int64_t>(625));
    scheduler.setPlaybackRate(9.0);
    EXPECT_EQ(scheduler.wallClockDeltaToMediaMs(500), static_cast<int64_t>(2'000));
}

} // namespace

int main() {
    testTimeMapInterpolationAndValidation();
    testCrossCorrelationFindsPositiveAndNegativeOffsets();
    testSponsorAwareSyncAndPlaybackRate();
    return ottest::report("video_align_test");
}
