#include "audio/SmartOrder.h"
#include "TestHarness.h"

#include <algorithm>
#include <array>
#include <vector>

int main() {
    using ot::audio::SmartTrack;
    const std::vector<SmartTrack> tracks{{128.0, 0.0, "8A", ""},
                                         {90.0, 0.0, "1B", ""},
                                         {128.0, 0.0, "9A", ""},
                                         {129.0, 0.0, "8B", ""}};
    const auto result = ot::audio::optimize(tracks);
    EXPECT_EQ(result.order.size(), tracks.size());
    auto order = result.order;
    std::sort(order.begin(), order.end());
    EXPECT_EQ(order, std::vector<int>({0, 1, 2, 3}));
    EXPECT(result.afterCost <= result.beforeCost + 1e-9);
    EXPECT(result.movedCount >= 0);
    return ottest::report("smartorder_test");
}
