#include "core/TasteModel.h"

#include "core/JsonSafe.h"
#include "core/PrivateSession.h"
#include "core/Util.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>

namespace ot::core {

using nlohmann::json;

namespace {

bool atomicWriteFile(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::string trimAscii(std::string_view s) {
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= 0x20) s.remove_prefix(1);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= 0x20) s.remove_suffix(1);
    return std::string(s);
}

} // namespace

int TasteModel::daypartOfHour(int localHour) {
    if (localHour < 0) return -1;
    const int h = ((localHour % 24) + 24) % 24;
    if (h < 6) return 0;   // late night
    if (h < 12) return 1;  // morning
    if (h < 18) return 2;  // afternoon
    return 3;              // evening
}

std::string TasteModel::foldKey(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool lastSpace = false;
    for (char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!lastSpace && !out.empty()) {
                out.push_back(' ');
                lastSpace = true;
            }
            continue;
        }
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(ch);
        lastSpace = false;
    }
    return trimAscii(out);
}

std::string TasteModel::trackKey(std::string_view title, std::string_view artist) {
    return foldKey(title) + "|" + foldKey(artist);
}

std::wstring TasteModel::reasonLabel(TasteReason reason, std::wstring_view detail) {
    switch (reason) {
        case TasteReason::ArtistAffinity:
            return detail.empty() ? std::wstring(L"Because you play this artist often")
                                  : (L"Because you play " + std::wstring(detail) + L" often");
        case TasteReason::RecentPlay:
            return L"Fits your recent listening session";
        case TasteReason::Daypart:
            return detail.empty() ? std::wstring(L"Matches what you play at this time of day")
                                  : (L"Popular in your " + std::wstring(detail) + L" sessions");
        case TasteReason::Liked:
            return L"From your Liked Songs";
        case TasteReason::Explore:
            return L"Fresh pick outside your usual rotation";
        case TasteReason::None:
            break;
    }
    return L"Recommended for your queue";
}

void TasteModel::record(std::string_view title, std::string_view artist, TasteOutcome outcome,
                        int localHour, int64_t nowUnix, bool respectsPrivateSession) {
    if (respectsPrivateSession && !privsession::records(privsession::Recorder::Stats)) return;
    const std::string aKey = foldKey(artist);
    const std::string tKey = trackKey(title, artist);
    if (aKey.empty() && tKey == "|") return;
    const int dp = daypartOfHour(localHour);
    const int64_t ts = nowUnix > 0 ? nowUnix : nowUnixMs() / 1000;

    auto apply = [&](TasteStat& st) {
        switch (outcome) {
            case TasteOutcome::Complete:
                st.plays += 1.0f;
                st.completions += 1.0f;
                st.lastPlayedUnix = ts;
                if (dp >= 0) st.daypart[static_cast<std::size_t>(dp)] += 1.0f;
                break;
            case TasteOutcome::Partial:
                st.plays += 0.4f;
                st.lastPlayedUnix = ts;
                break;
            case TasteOutcome::Skip:
                st.skips += 1.0f;
                break;
            case TasteOutcome::Like:
                st.liked = true;
                st.plays += 1.2f;
                st.lastPlayedUnix = ts;
                break;
            case TasteOutcome::Block:
                st.skips += 3.0f;
                st.liked = false;
                break;
        }
    };
    if (!aKey.empty()) {
        apply(artists_[aKey]);
        if (artistDisplay_.find(aKey) == artistDisplay_.end()) artistDisplay_[aKey] = std::string(artist);
    }
    if (tKey != "|") apply(tracks_[tKey]);
    ++totalEvents_;
    if (outcome == TasteOutcome::Complete) ++completions_;
    else if (outcome == TasteOutcome::Skip) ++skips_;
}

TasteScore TasteModel::scoreCandidate(std::string_view title, std::string_view artist,
                                      int localHour, int64_t nowUnix,
                                      bool isLiked, float discovery) const {
    TasteScore out;
    const std::string aKey = foldKey(artist);
    const std::string tKey = trackKey(title, artist);
    const int dp = daypartOfHour(localHour);
    const int64_t ts = nowUnix > 0 ? nowUnix : nowUnixMs() / 1000;

    float artistScore = 0.0f;
    float trackScore = 0.0f;
    float daypartScore = 0.0f;
    float recencyBonus = 0.0f;
    float likeBonus = isLiked ? 0.8f : 0.0f;
    float exploreBonus = 0.0f;

    if (const auto ait = artists_.find(aKey); ait != artists_.end()) {
        const auto& st = ait->second;
        artistScore = std::log1p((std::max)(0.0f, st.plays)) * 0.85f - std::log1p(st.skips) * 0.65f;
        if (dp >= 0) daypartScore = std::log1p(st.daypart[static_cast<std::size_t>(dp)]) * 0.55f;
        if (st.lastPlayedUnix > 0 && ts >= st.lastPlayedUnix) {
            const double ageDays = static_cast<double>(ts - st.lastPlayedUnix) / 86400.0;
            if (ageDays < 7.0) recencyBonus = static_cast<float>(0.45 * (1.0 - ageDays / 7.0));
        }
        if (st.liked) likeBonus = (std::max)(likeBonus, 0.7f);
    } else {
        exploreBonus = std::clamp(discovery, 0.0f, 1.0f) * 1.1f;
    }

    if (const auto tit = tracks_.find(tKey); tit != tracks_.end()) {
        const auto& st = tit->second;
        trackScore = std::log1p((std::max)(0.0f, st.plays)) * 0.45f - std::log1p(st.skips) * 0.9f;
        if (st.liked) likeBonus = (std::max)(likeBonus, 1.0f);
    }

    out.score = artistScore + trackScore + daypartScore + recencyBonus + likeBonus + exploreBonus;

    float best = 0.0f;
    if (likeBonus > best) { best = likeBonus; out.reason = TasteReason::Liked; }
    if (artistScore > best) { best = artistScore; out.reason = TasteReason::ArtistAffinity; }
    if (daypartScore > best) { best = daypartScore; out.reason = TasteReason::Daypart; }
    if (recencyBonus > best) { best = recencyBonus; out.reason = TasteReason::RecentPlay; }
    if (exploreBonus > best && out.reason == TasteReason::None) { out.reason = TasteReason::Explore; }

    static constexpr const wchar_t* kPartNames[]{L"late-night", L"morning", L"afternoon", L"evening"};
    std::wstring detail;
    if (out.reason == TasteReason::ArtistAffinity && !artist.empty()) detail = toWide(artist);
    else if (out.reason == TasteReason::Daypart && dp >= 0 && dp < 4) detail = kPartNames[dp];
    out.explanation = reasonLabel(out.reason, detail);
    return out;
}

std::wstring TasteModel::explainTrack(std::string_view title, std::string_view artist,
                                      int localHour, bool isLiked) const {
    return scoreCandidate(title, artist, localHour, 0, isLiked, 0.35f).explanation;
}

std::vector<std::string> TasteModel::topArtists(std::size_t limit) const {
    std::vector<std::pair<float, std::string>> ranked;
    ranked.reserve(artists_.size());
    for (const auto& [key, st] : artists_) {
        const float affinity = st.plays + st.completions * 0.5f - st.skips * 0.7f;
        if (affinity <= 0.0f) continue;
        const auto disp = artistDisplay_.find(key);
        ranked.emplace_back(affinity, disp != artistDisplay_.end() ? disp->second : key);
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::string> out;
    for (std::size_t i = 0; i < ranked.size() && i < limit; ++i) out.push_back(std::move(ranked[i].second));
    return out;
}

void TasteModel::clear() {
    artists_.clear();
    tracks_.clear();
    artistDisplay_.clear();
    totalEvents_ = 0;
    completions_ = 0;
    skips_ = 0;
}

bool TasteModel::load(const std::filesystem::path& file) {
    clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    totalEvents_ = jsonUint64(doc, "totalEvents", 0);
    completions_ = jsonUint64(doc, "completions", 0);
    skips_ = jsonUint64(doc, "skips", 0);
    auto readMap = [](const json& obj, std::unordered_map<std::string, TasteStat>& out) {
        if (!obj.is_object()) return;
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            if (!it.value().is_object()) continue;
            TasteStat st;
            st.plays = jsonFloat(it.value(), "p", 0.0f);
            st.skips = jsonFloat(it.value(), "s", 0.0f);
            st.completions = jsonFloat(it.value(), "c", 0.0f);
            st.liked = jsonBool(it.value(), "l", false);
            st.lastPlayedUnix = jsonInt64(it.value(), "t", 0);
            if (it.value().contains("d") && it.value()["d"].is_array()) {
                for (std::size_t i = 0; i < 4 && i < it.value()["d"].size(); ++i) {
                    const auto& dv = it.value()["d"][i];
                    if (dv.is_number()) st.daypart[i] = static_cast<float>(dv.get<double>());
                }
            }
            out[it.key()] = st;
        }
    };
    if (doc.contains("artists")) readMap(doc["artists"], artists_);
    if (doc.contains("tracks")) readMap(doc["tracks"], tracks_);
    if (doc.contains("artistDisplay") && doc["artistDisplay"].is_object()) {
        for (auto it = doc["artistDisplay"].begin(); it != doc["artistDisplay"].end(); ++it) {
            if (it.value().is_string()) artistDisplay_[it.key()] = it.value().get<std::string>();
        }
    }
    return true;
}

bool TasteModel::save(const std::filesystem::path& file) const {
    auto writeMap = [](const std::unordered_map<std::string, TasteStat>& map) {
        json obj = json::object();
        for (const auto& [k, st] : map) {
            obj[k] = {
                {"p", st.plays},
                {"s", st.skips},
                {"c", st.completions},
                {"l", st.liked},
                {"t", st.lastPlayedUnix},
                {"d", {st.daypart[0], st.daypart[1], st.daypart[2], st.daypart[3]}}
            };
        }
        return obj;
    };
    json doc{
        {"version", 1},
        {"totalEvents", totalEvents_},
        {"completions", completions_},
        {"skips", skips_},
        {"artists", writeMap(artists_)},
        {"tracks", writeMap(tracks_)},
        {"artistDisplay", artistDisplay_}
    };
    return atomicWriteFile(file, doc.dump(2));
}

} // namespace ot::core
