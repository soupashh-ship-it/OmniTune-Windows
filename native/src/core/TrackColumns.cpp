#include "core/TrackColumns.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <regex>

namespace ot::core {

namespace {

std::string trimAscii(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string asciiLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

} // namespace

TrackColumn parseTrackColumns(std::string_view raw) {
    const std::string trimmed = trimAscii(raw);
    if (trimmed.empty()) return TrackColumn::Default;
    if (trimmed == "-") return TrackColumn::None;

    TrackColumn cols = TrackColumn::None;
    size_t pos = 0;
    while (pos < trimmed.size()) {
        const size_t comma = trimmed.find(',', pos);
        const std::string tok = asciiLower(trimAscii(
            std::string_view(trimmed).substr(pos, comma == std::string_view::npos ? trimmed.size() - pos : comma - pos)));
        if (tok == "album") cols = cols | TrackColumn::Album;
        else if (tok == "added") cols = cols | TrackColumn::Added;
        else if (tok == "year") cols = cols | TrackColumn::Year;
        else if (tok == "plays") cols = cols | TrackColumn::Plays;
        else if (tok == "bpm") cols = cols | TrackColumn::Bpm;
        else if (tok == "key") cols = cols | TrackColumn::Key;
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return cols;
}

std::string serializeTrackColumns(TrackColumn cols) {
    if (cols == TrackColumn::Default) return "";
    if (cols == TrackColumn::None) return "-";
    std::string out;
    auto add = [&](TrackColumn flag, const char* name) {
        if (!hasTrackColumn(cols, flag)) return;
        if (!out.empty()) out.push_back(',');
        out.append(name);
    };
    add(TrackColumn::Album, "album");
    add(TrackColumn::Added, "added");
    add(TrackColumn::Year, "year");
    add(TrackColumn::Plays, "plays");
    add(TrackColumn::Bpm, "bpm");
    add(TrackColumn::Key, "key");
    return out;
}

TrackColumnLayout computeTrackColumnLayout(double totalWidth, TrackColumn requested, bool hasPlays, bool compact) {
    TrackColumnLayout layout;
    layout.showAlbum = hasTrackColumn(requested, TrackColumn::Album);
    layout.showAdded = hasTrackColumn(requested, TrackColumn::Added);
    layout.showYear = hasTrackColumn(requested, TrackColumn::Year);
    layout.showPlays = hasPlays && hasTrackColumn(requested, TrackColumn::Plays);
    layout.showBpm = hasTrackColumn(requested, TrackColumn::Bpm);
    layout.showKey = hasTrackColumn(requested, TrackColumn::Key);
    layout.showQueueButton = true;

    const double titleMin = compact ? 200.0 : 240.0;
    const double artW = compact ? TrackColumnLayout::kArtCompactW : TrackColumnLayout::kArtW;

    const auto fixedWidth = [&] {
        double w = TrackColumnLayout::kPadX * 2 + TrackColumnLayout::kNumW + TrackColumnLayout::kGap + artW + 12.0 +
                   titleMin + TrackColumnLayout::kActionW + TrackColumnLayout::kGap + TrackColumnLayout::kDurW +
                   TrackColumnLayout::kGap + TrackColumnLayout::kActionW;
        if (layout.showQueueButton) w += TrackColumnLayout::kActionW + 4.0;
        if (layout.showAdded) w += TrackColumnLayout::kGap + TrackColumnLayout::kAddedW;
        if (layout.showYear) w += TrackColumnLayout::kGap + TrackColumnLayout::kYearW;
        if (layout.showPlays) w += TrackColumnLayout::kGap + TrackColumnLayout::kPlaysW;
        if (layout.showBpm) w += TrackColumnLayout::kGap + TrackColumnLayout::kBpmW;
        if (layout.showKey) w += TrackColumnLayout::kGap + TrackColumnLayout::kKeyW;
        if (layout.showAlbum) w += TrackColumnLayout::kGap + TrackColumnLayout::kAlbumMin;
        return w;
    };

    if (fixedWidth() > totalWidth && layout.showPlays) layout.showPlays = false;
    if (fixedWidth() > totalWidth && layout.showKey) layout.showKey = false;
    if (fixedWidth() > totalWidth && layout.showBpm) layout.showBpm = false;
    if (fixedWidth() > totalWidth && layout.showYear) layout.showYear = false;
    if (fixedWidth() > totalWidth && layout.showAdded) layout.showAdded = false;
    if (fixedWidth() > totalWidth && layout.showAlbum) layout.showAlbum = false;
    if (fixedWidth() > totalWidth && layout.showQueueButton) layout.showQueueButton = false;

    if (layout.showAlbum) {
        const double rem = std::max(0.0, totalWidth - (fixedWidth() - TrackColumnLayout::kAlbumMin));
        layout.albumWidth = std::clamp(rem * 0.36, TrackColumnLayout::kAlbumMin, TrackColumnLayout::kAlbumMax);
    }
    return layout;
}

std::string extractSearchFilters(std::string_view query, std::optional<std::pair<double, double>>& bpmRange,
                                 std::string& genreFilter) {
    bpmRange.reset();
    genreFilter.clear();
    std::string rem = trimAscii(query);
    if (rem.empty()) return {};

    static const std::regex kBpmRegex(R"((?:^|\s)bpm:([<>]?\d+(?:-\d+)?))", std::regex::icase);
    std::smatch m;
    if (std::regex_search(rem, m, kBpmRegex)) {
        const std::string raw = m[1].str();
        const auto dash = raw.find('-');
        if (dash != std::string::npos) {
            char* ea = nullptr;
            char* eb = nullptr;
            const double a = std::strtod(raw.substr(0, dash).c_str(), &ea);
            const double b = std::strtod(raw.substr(dash + 1).c_str(), &eb);
            if (ea != raw.c_str() && eb != raw.c_str() + dash + 1)
                bpmRange = {std::min(a, b), std::max(a, b)};
        } else if (raw.front() == '>') {
            char* e = nullptr;
            const double gt = std::strtod(raw.c_str() + 1, &e);
            if (e != raw.c_str() + 1) bpmRange = {gt + 0.5, 999.0};
        } else if (raw.front() == '<') {
            char* e = nullptr;
            const double lt = std::strtod(raw.c_str() + 1, &e);
            if (e != raw.c_str() + 1) bpmRange = {1.0, std::max(1.0, lt - 0.5)};
        } else {
            char* e = nullptr;
            const double exact = std::strtod(raw.c_str(), &e);
            if (e != raw.c_str()) bpmRange = {exact * 0.98, exact * 1.02};
        }
        rem = trimAscii(rem.substr(0, static_cast<size_t>(m.position())) + " " +
                        rem.substr(static_cast<size_t>(m.position() + m.length())));
    }

    static const std::regex kGenreRegex(R"((?:^|\s)(?:genre|t(?:u|\xC3\xBC)r):("[^"]+"|\S+))", std::regex::icase);
    if (std::regex_search(rem, m, kGenreRegex)) {
        std::string g = m[1].str();
        if (g.size() >= 2 && g.front() == '"' && g.back() == '"') g = g.substr(1, g.size() - 2);
        genreFilter = g;
        rem = trimAscii(rem.substr(0, static_cast<size_t>(m.position())) + " " +
                        rem.substr(static_cast<size_t>(m.position() + m.length())));
    }

    static const std::regex kSpaces(R"(\s+)");
    return trimAscii(std::regex_replace(rem, kSpaces, " "));
}

} // namespace ot::core
