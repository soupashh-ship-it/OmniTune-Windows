// Podcasting 2.0 chapter JSON and RSS duration/time helpers.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ot::core {

std::vector<nlohmann::json> parsePodcastChaptersJson(std::string_view document);
void finishPodcastChapters(std::vector<nlohmann::json>& chapters, int64_t durationMs);
int64_t parsePodcastDurationMs(std::string_view text);
int64_t parsePodcastChapterTimeMs(std::string_view text);

} // namespace ot::core
