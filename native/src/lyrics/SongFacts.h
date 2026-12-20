#pragma once
// About the Song (D4-20): Genius meaning/description + 10 song relationship kinds
// (samples, sampled_in, interpolates, covers, remixes, live) with MusicBrainz fallback.

#include "core/Http.h"
#include "lyrics/LyricsProvider.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ot::lyrics {

enum class SongRelationKind : uint8_t {
    Samples,
    SampledIn,
    Interpolates,
    InterpolatedBy,
    CoverOf,
    CoveredBy,
    RemixOf,
    RemixedBy,
    LiveVersionOf,
    PerformedLiveAs,
};

struct SongRelation {
    SongRelationKind kind = SongRelationKind::Samples;
    std::string title;
    std::string artist;
    std::string url;
};

struct SongFacts {
    std::string title;
    std::string artist;
    std::string description;
    std::string releaseDate;
    std::string album;
    std::string url;
    std::string source; // "genius" or "musicbrainz"
    std::vector<SongRelation> relations;
};

const char* songRelationLabel(SongRelationKind kind);
std::wstring songRelationLabelWide(SongRelationKind kind);

// Strict HTTPS + exact host allowlist validation (genius.com, api.genius.com, musicbrainz.org).
bool isAllowedSongFactsUrl(std::string_view url);

// Offline parsers for Genius and MusicBrainz JSON responses.
std::optional<int64_t> parseGeniusSongSearchId(std::string_view jsonBody,
                                               std::string_view expectedTitle,
                                               std::string_view expectedArtist);
std::optional<SongFacts> parseGeniusSongDetails(std::string_view jsonBody);
std::optional<SongFacts> parseMusicBrainzRecordingFacts(std::string_view jsonBody);

// End-to-end fetcher: Genius search -> Genius song details -> MusicBrainz fallback.
std::optional<SongFacts> fetchSongFacts(std::string_view title,
                                        std::string_view artist,
                                        const HttpGetFn& transport = {});

} // namespace ot::lyrics
