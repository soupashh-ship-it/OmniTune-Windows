#include "lyrics/SongFacts.h"
#include "core/JsonSafe.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <map>

namespace ot::lyrics {
namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxFactsResponseBytes = 2 * 1024 * 1024;
constexpr std::size_t kMaxRelationsPerKind = 12;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3 / 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::optional<SongRelationKind> mapGeniusRelationshipType(std::string_view type) {
    const std::string t = toLowerAscii(type);
    if (t == "samples") return SongRelationKind::Samples;
    if (t == "sampled_in") return SongRelationKind::SampledIn;
    if (t == "interpolates") return SongRelationKind::Interpolates;
    if (t == "interpolated_by") return SongRelationKind::InterpolatedBy;
    if (t == "cover_of") return SongRelationKind::CoverOf;
    if (t == "covered_by") return SongRelationKind::CoveredBy;
    if (t == "remix_of") return SongRelationKind::RemixOf;
    if (t == "remixed_by") return SongRelationKind::RemixedBy;
    if (t == "live_version_of") return SongRelationKind::LiveVersionOf;
    if (t == "performed_live_as") return SongRelationKind::PerformedLiveAs;
    return std::nullopt;
}

std::string trimWhitespace(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

} // namespace

const char* songRelationLabel(SongRelationKind kind) {
    switch (kind) {
        case SongRelationKind::Samples: return "Samples";
        case SongRelationKind::SampledIn: return "Sampled in";
        case SongRelationKind::Interpolates: return "Interpolates";
        case SongRelationKind::InterpolatedBy: return "Interpolated by";
        case SongRelationKind::CoverOf: return "Cover of";
        case SongRelationKind::CoveredBy: return "Covered by";
        case SongRelationKind::RemixOf: return "Remix of";
        case SongRelationKind::RemixedBy: return "Remixed by";
        case SongRelationKind::LiveVersionOf: return "Live version of";
        case SongRelationKind::PerformedLiveAs: return "Performed live as";
    }
    return "Related";
}

std::wstring songRelationLabelWide(SongRelationKind kind) {
    const char* s = songRelationLabel(kind);
    return std::wstring(s, s + std::char_traits<char>::length(s));
}

bool isAllowedSongFactsUrl(std::string_view url) {
    constexpr std::string_view kPrefix = "https://";
    if (url.size() <= kPrefix.size()) return false;
    if (toLowerAscii(url.substr(0, kPrefix.size())) != kPrefix) return false;
    const std::size_t hostStart = kPrefix.size();
    const std::size_t hostEnd = url.find_first_of("/?#", hostStart);
    const std::string_view authority =
        (hostEnd == std::string_view::npos) ? url.substr(hostStart) : url.substr(hostStart, hostEnd - hostStart);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    std::string host = toLowerAscii(authority);
    if (auto colon = host.find(':'); colon != std::string::npos) {
        if (host.substr(colon) != ":443") return false;
        host.resize(colon);
    }
    return host == "genius.com" || host == "api.genius.com" || host == "musicbrainz.org";
}

std::optional<int64_t> parseGeniusSongSearchId(std::string_view jsonBody,
                                               std::string_view expectedTitle,
                                               std::string_view expectedArtist) {
    if (jsonBody.empty() || jsonBody.size() > kMaxFactsResponseBytes) return std::nullopt;
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return std::nullopt;
    if (!root.contains("response") || !root["response"].is_object()) return std::nullopt;
    const auto& resp = root["response"];

    std::vector<const Json*> hits;
    if (resp.contains("sections") && resp["sections"].is_array()) {
        for (const auto& sec : resp["sections"]) {
            if (sec.is_object() && sec.contains("hits") && sec["hits"].is_array()) {
                for (const auto& h : sec["hits"]) hits.push_back(&h);
            }
        }
    } else if (resp.contains("hits") && resp["hits"].is_array()) {
        for (const auto& h : resp["hits"]) hits.push_back(&h);
    }

    const std::string wantTitle = foldLyricsTitle(expectedTitle);
    const std::string wantArtist = toLowerAscii(expectedArtist);
    int64_t bestId = 0;
    int bestScore = 0;

    for (const Json* hit : hits) {
        if (!hit->is_object() || !hit->contains("result") || !(*hit)["result"].is_object()) continue;
        const auto& r = (*hit)["result"];
        const int64_t id = ot::core::jsonInt64(r, "id", 0);
        if (id <= 0) continue;
        const std::string t = foldLyricsTitle(ot::core::jsonStr(r, "title"));
        const std::string fallbackArtist =
            (r.contains("primary_artist") && r["primary_artist"].is_object())
                ? ot::core::jsonStr(r["primary_artist"], "name")
                : std::string{};
        const std::string a = toLowerAscii(ot::core::jsonStr(r, "artist_names", fallbackArtist));
        int score = 0;
        if (!wantTitle.empty() && !t.empty()) {
            if (t == wantTitle) score += 10;
            else if (t.find(wantTitle) != std::string::npos || wantTitle.find(t) != std::string::npos) score += 5;
        }
        if (!wantArtist.empty() && !a.empty() &&
            (a.find(wantArtist) != std::string::npos || wantArtist.find(a) != std::string::npos)) {
            score += 6;
        }
        if (score > bestScore) {
            bestScore = score;
            bestId = id;
        }
    }
    return bestId > 0 ? std::optional<int64_t>(bestId) : std::nullopt;
}

std::optional<SongFacts> parseGeniusSongDetails(std::string_view jsonBody) {
    if (jsonBody.empty() || jsonBody.size() > kMaxFactsResponseBytes) return std::nullopt;
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return std::nullopt;
    if (!root.contains("response") || !root["response"].is_object()) return std::nullopt;
    const auto& resp = root["response"];
    if (!resp.contains("song") || !resp["song"].is_object()) return std::nullopt;
    const auto& song = resp["song"];

    SongFacts facts;
    facts.source = "genius";
    facts.title = ot::core::jsonStr(song, "title");
    facts.artist = ot::core::jsonStr(song, "artist_names");
    if (facts.artist.empty() && song.contains("primary_artist") && song["primary_artist"].is_object()) {
        facts.artist = ot::core::jsonStr(song["primary_artist"], "name");
    }
    facts.releaseDate = ot::core::jsonStr(song, "release_date_for_display", ot::core::jsonStr(song, "release_date"));
    facts.url = ot::core::jsonStr(song, "url");
    if (song.contains("album") && song["album"].is_object()) {
        facts.album = ot::core::jsonStr(song["album"], "name");
    }
    if (song.contains("description") && song["description"].is_object()) {
        std::string plain = trimWhitespace(ot::core::jsonStr(song["description"], "plain"));
        if (plain != "?" && plain != "N/A") {
            facts.description = std::move(plain);
        }
    }

    if (song.contains("song_relationships") && song["song_relationships"].is_array()) {
        std::map<SongRelationKind, std::size_t> perKind;
        for (const auto& group : song["song_relationships"]) {
            if (!group.is_object()) continue;
            auto kind = mapGeniusRelationshipType(ot::core::jsonStr(group, "relationship_type"));
            if (!kind) continue;
            if (!group.contains("songs") || !group["songs"].is_array()) continue;
            for (const auto& rel : group["songs"]) {
                if (perKind[*kind] >= kMaxRelationsPerKind) break;
                if (!rel.is_object()) continue;
                SongRelation item;
                item.kind = *kind;
                item.title = ot::core::jsonStr(rel, "title");
                item.artist = ot::core::jsonStr(rel, "artist_names");
                if (item.artist.empty() && rel.contains("primary_artist") && rel["primary_artist"].is_object()) {
                    item.artist = ot::core::jsonStr(rel["primary_artist"], "name");
                }
                item.url = ot::core::jsonStr(rel, "url");
                if (!item.title.empty()) {
                    facts.relations.push_back(std::move(item));
                    ++perKind[*kind];
                }
            }
        }
    }

    if (facts.description.empty() && facts.relations.empty() && facts.releaseDate.empty()) {
        return std::nullopt;
    }
    return facts;
}

std::optional<SongFacts> parseMusicBrainzRecordingFacts(std::string_view jsonBody) {
    if (jsonBody.empty() || jsonBody.size() > kMaxFactsResponseBytes) return std::nullopt;
    const Json root = Json::parse(jsonBody, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return std::nullopt;
    if (!root.contains("recordings") || !root["recordings"].is_array() || root["recordings"].empty()) {
        return std::nullopt;
    }
    const auto& rec = root["recordings"][0];
    if (!rec.is_object()) return std::nullopt;

    SongFacts facts;
    facts.source = "musicbrainz";
    facts.title = ot::core::jsonStr(rec, "title");
    if (rec.contains("artist-credit") && rec["artist-credit"].is_array() && !rec["artist-credit"].empty()) {
        const auto& ac = rec["artist-credit"][0];
        if (ac.is_object()) facts.artist = ot::core::jsonStr(ac, "name");
    }
    facts.releaseDate = ot::core::jsonStr(rec, "first-release-date");
    if (rec.contains("releases") && rec["releases"].is_array() && !rec["releases"].empty()) {
        const auto& rel = rec["releases"][0];
        if (rel.is_object()) facts.album = ot::core::jsonStr(rel, "title");
    }
    const std::string disambig = trimWhitespace(ot::core::jsonStr(rec, "disambiguation"));
    if (!disambig.empty()) {
        facts.description = disambig;
    } else if (!facts.album.empty() || !facts.releaseDate.empty()) {
        facts.description = "Recorded by " + facts.artist;
        if (!facts.album.empty()) facts.description += " on " + facts.album;
        if (!facts.releaseDate.empty()) facts.description += " (" + facts.releaseDate + ")";
        facts.description += ".";
    }
    const std::string mbid = ot::core::jsonStr(rec, "id");
    if (!mbid.empty()) facts.url = "https://musicbrainz.org/recording/" + mbid;
    return facts.description.empty() ? std::nullopt : std::optional<SongFacts>(std::move(facts));
}

std::optional<SongFacts> fetchSongFacts(std::string_view title,
                                        std::string_view artist,
                                        const HttpGetFn& transport) {
    if (title.empty()) return std::nullopt;
    const auto doGet = [&](std::string_view url, const std::vector<std::pair<std::string, std::string>>& headers) {
        if (!isAllowedSongFactsUrl(url)) {
            ot::core::HttpResponse blocked;
            blocked.error = "Blocked song facts URL";
            return blocked;
        }
        return transport ? transport(url, headers) : ot::core::HttpClient::get().get(url, headers);
    };

    const std::string q = std::string(artist) + (artist.empty() ? "" : " ") + std::string(title);
    const std::string searchUrl = "https://genius.com/api/search/song?q=" + urlEncode(q);
    const std::vector<std::pair<std::string, std::string>> geniusHeaders = {{"Accept", "application/json"}};
    auto searchResp = doGet(searchUrl, geniusHeaders);
    if (searchResp.ok()) {
        if (auto songId = parseGeniusSongSearchId(searchResp.body, title, artist)) {
            const std::string detailsUrl =
                "https://genius.com/api/songs/" + std::to_string(*songId) + "?text_format=plain";
            auto detailsResp = doGet(detailsUrl, geniusHeaders);
            if (detailsResp.ok()) {
                if (auto facts = parseGeniusSongDetails(detailsResp.body)) {
                    return facts;
                }
            }
        }
    }

    auto escapeLucene = [](std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\' || c == '"') out.push_back('\\');
            out.push_back(c);
        }
        return out;
    };
    std::string mbQuery = "recording:\"" + escapeLucene(title) + "\"";
    if (!artist.empty()) mbQuery += " AND artist:\"" + escapeLucene(artist) + "\"";
    const std::string mbUrl =
        "https://musicbrainz.org/ws/2/recording/?fmt=json&limit=1&query=" + urlEncode(mbQuery);
    const std::vector<std::pair<std::string, std::string>> mbHeaders = {
        {"Accept", "application/json"},
        {"User-Agent", "OmniTune/0.4.6"},
    };
    auto mbResp = doGet(mbUrl, mbHeaders);
    if (mbResp.ok()) {
        return parseMusicBrainzRecordingFacts(mbResp.body);
    }
    return std::nullopt;
}

} // namespace ot::lyrics
