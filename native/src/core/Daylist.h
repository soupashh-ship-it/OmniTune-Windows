// Dynamic Daylist generator (Wave 2B, D2-05): mirrors ShadeTube 0.18.0 src/app/Daylist.
// Builds personalized time-of-day mixes (Morning / Afternoon / Evening / Late Night + Weekend) from History + TasteModel.
#pragma once

#include "core/HistoryStore.h"
#include "core/TasteModel.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ot::core {

enum class DaylistPart { LateNight, Morning, Afternoon, Evening };

struct DaylistTrack {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    std::string coverUrl;
    int64_t durationMs = 0;
    float score = 0.0f;
    std::wstring reason;
};

struct DaylistMix {
    DaylistPart part = DaylistPart::Evening;
    bool weekend = false;
    std::wstring title;       // e.g. "Friday evening mix"
    std::wstring subtitle;    // e.g. "Warm & familiar · refreshed for 18:00–22:00"
    std::wstring windowLabel; // e.g. "18:00–22:00"
    std::vector<DaylistTrack> tracks;
};

DaylistPart daylistPartForHour(int localHour);
std::wstring daylistPartLabel(DaylistPart part);
std::wstring daylistWindowLabel(DaylistPart part);

// Generates a personalized Daylist mix from local listening history & TasteModel.
DaylistMix buildDaylistMix(const std::vector<HistoryEntry>& history,
                           const TasteModel& taste,
                           int localHour,
                           int localWeekday, // 0=Sunday .. 6=Saturday
                           std::size_t maxTracks = 25);

} // namespace ot::core
