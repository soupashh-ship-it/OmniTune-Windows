#include "core/Daylist.h"

#include "core/Util.h"

#include <algorithm>
#include <array>
#include <ctime>
#include <unordered_map>

namespace ot::core {

DaylistPart daylistPartForHour(int localHour) {
    const int h = ((localHour % 24) + 24) % 24;
    if (h >= 2 && h < 6) return DaylistPart::LateNight;
    if (h >= 6 && h < 12) return DaylistPart::Morning;
    if (h >= 12 && h < 18) return DaylistPart::Afternoon;
    return DaylistPart::Evening;
}

std::wstring daylistPartLabel(DaylistPart part) {
    switch (part) {
        case DaylistPart::LateNight: return L"late night";
        case DaylistPart::Morning: return L"morning";
        case DaylistPart::Afternoon: return L"afternoon";
        case DaylistPart::Evening: return L"evening";
    }
    return L"daylist";
}

std::wstring daylistWindowLabel(DaylistPart part) {
    switch (part) {
        case DaylistPart::LateNight: return L"02:00\u201306:00";
        case DaylistPart::Morning: return L"06:00\u201312:00";
        case DaylistPart::Afternoon: return L"12:00\u201318:00";
        case DaylistPart::Evening: return L"18:00\u201302:00";
    }
    return L"";
}

DaylistMix buildDaylistMix(const std::vector<HistoryEntry>& history,
                           const TasteModel& taste,
                           int localHour,
                           int localWeekday,
                           std::size_t maxTracks) {
    DaylistMix mix;
    mix.part = daylistPartForHour(localHour);
    const int wd = ((localWeekday % 7) + 7) % 7;
    mix.weekend = (wd == 0 || wd == 6 || (wd == 5 && mix.part == DaylistPart::Evening));
    static constexpr std::array<const wchar_t*, 7> kDays{
        L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"};
    mix.title = std::wstring(kDays[static_cast<std::size_t>(wd)]) + L" " + daylistPartLabel(mix.part);
    mix.windowLabel = daylistWindowLabel(mix.part);
    mix.subtitle = (mix.weekend ? L"Weekend rotation \u00B7 " : L"Daily rotation \u00B7 ") + mix.windowLabel;

    struct Agg {
        DaylistTrack track;
        float weight = 0.0f;
    };
    std::unordered_map<std::string, Agg> agg;
    const int64_t nowSec = nowUnixMs() / 1000;

    for (const auto& entry : history) {
        if (entry.trackName.empty()) continue;
        const std::string key = TasteModel::trackKey(entry.trackName, entry.artistName);
        if (key == "|") continue;

        float slotWeight = 0.45f;
        if (entry.startedAtUnix > 0) {
            std::time_t tt = static_cast<std::time_t>(entry.startedAtUnix);
            std::tm lm{};
            if (localtime_s(&lm, &tt) == 0) {
                const auto entryPart = daylistPartForHour(lm.tm_hour);
                if (entryPart == mix.part) slotWeight = 1.4f;
                else if ((static_cast<int>(entryPart) + 1) % 4 == static_cast<int>(mix.part) ||
                         (static_cast<int>(mix.part) + 1) % 4 == static_cast<int>(entryPart)) {
                    slotWeight = 0.8f;
                }
                if (lm.tm_wday == wd) slotWeight *= 1.25f;
            }
        }
        auto& bucket = agg[key];
        if (bucket.track.title.empty()) {
            bucket.track.id = entry.trackId;
            bucket.track.title = entry.trackName;
            bucket.track.artist = entry.artistName;
            bucket.track.album = entry.albumName;
            bucket.track.coverUrl = entry.coverUrl;
            bucket.track.durationMs = entry.durationMs;
        }
        bucket.weight += slotWeight;
    }

    std::vector<DaylistTrack> ranked;
    ranked.reserve(agg.size());
    for (auto& [k, bucket] : agg) {
        const auto ts = taste.scoreCandidate(bucket.track.title, bucket.track.artist, localHour, nowSec, false, 0.2f);
        bucket.track.score = bucket.weight + ts.score * 0.6f;
        bucket.track.reason = ts.explanation;
        ranked.push_back(std::move(bucket.track));
    }
    std::sort(ranked.begin(), ranked.end(), [](const DaylistTrack& a, const DaylistTrack& b) {
        return a.score > b.score;
    });

    // Limit to max 3 tracks per artist for healthy variety.
    std::unordered_map<std::string, int> perArtist;
    for (auto& tr : ranked) {
        const std::string aKey = TasteModel::foldKey(tr.artist);
        if (!aKey.empty() && perArtist[aKey] >= 3) continue;
        if (!aKey.empty()) ++perArtist[aKey];
        mix.tracks.push_back(std::move(tr));
        if (mix.tracks.size() >= maxTracks) break;
    }
    return mix;
}

} // namespace ot::core
