#pragma once
// Opt-in, disposable visual fixtures. Normal launches never allocate fixture data.
#include "ui/Shell.h"
#include "core/Util.h"
#include <cstdlib>
#include <filesystem>
#include <string>

namespace ot::app::qa {
inline std::filesystem::path fixtureRoot() {
    const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE");
    const wchar_t* data = _wgetenv(L"OMNITUNE_DATA_DIR");
    if (!mode || !*mode || !data || !*data) return {};
    std::error_code ec;
    auto root = std::filesystem::weakly_canonical(data, ec);
    if (ec) return {};
    auto temp = std::filesystem::weakly_canonical(std::filesystem::temp_directory_path(), ec);
    if (ec) return {};
    auto relative = root.lexically_relative(temp);
    if (relative.empty() || *relative.begin() == L".." || !std::filesystem::is_regular_file(root / L".batch3-qa", ec)) return {};
    return root;
}
inline void seedBatch3(ot::ui::ShellState& s) {
    auto root = fixtureRoot();
    if (root.empty()) return;
    const std::wstring mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE");
    const auto art = [&](int i) { return (root / L"qa-art" / (L"cover-" + std::to_wstring(i % 12) + L".png")).wstring(); };
    const wchar_t* titles[] = {L"Where the Horizon Holds Its Breath", L"Glass Meridian", L"Night Transit",
        L"An Atlas of Quiet Places and the Light Between Distant Cities", L"Saltwater Signals",
        L"After the Last Blue", L"Low Frequency Coast", L"Paper Satellites", L"Northbound",
        L"Silver Tides", L"Open Water", L"First Light"};
    s.artistFollowAvailable = true;
    s.artistId = "qa-artist"; s.artistName = L"Meridian Atlas";
    s.artistImage = art(0); s.artistBanner = (root / L"qa-art" / L"banner.png").wstring();
    s.artistMonthlyListeners = 1284600;
    s.artistBio = L"Meridian Atlas makes cinematic electronic music shaped by coastal landscapes and late-night radio.";
    s.albumName = L"Glass Meridian"; s.albumArtist = s.artistName; s.albumCover = art(1);
    s.albumDate = L"2024-09-13"; s.albumLabel = L"Northline Records";
    s.albumIsPlaylist = mode == L"external" || mode == L"blend";
    s.albumId = mode == L"blend" ? "blend:qa" : mode == L"external" ? "spotify:playlist:qa" : "qa-album";
    if (mode == L"external") { s.albumName = L"Night Signals"; s.albumArtist = L"Northline Records"; }
    if (mode == L"blend") { s.albumName = L"Taste Blend"; s.albumArtist = L"Meridian Atlas & Alex"; }
    s.trackInfoTitle = titles[3]; s.trackInfoArtist = s.artistName; s.trackInfoAlbum = s.albumName;
    s.trackInfoCover = art(1); s.trackInfoPath = (root / L"Audio" / L"Northbound.wav").wstring();
    s.trackInfoDurationMs = 247000; s.trackInfoBpm = 112;
    s.trackInfoBackRoute = ot::ui::Route::Album;
    s.localFilesLoaded = true;
    s.localFilesFolders = {(root / L"Music" / L"Electronic").wstring(), (root / L"Music" / L"Jazz").wstring()};
    s.localPlaylists.clear();
    ot::ui::LocalPlaylistRowState playlist;
    playlist.id = "qa-playlist"; playlist.name = L"Coastal Frequencies"; playlist.description = L"A collection for the long way home.";
    playlist.coverPath = art(2);
    for (int i = 0; i < 12; ++i) {
        const std::string id = "qa-track-" + std::to_string(i);
        const std::wstring album = i < 6 ? L"Glass Meridian" : L"Night Transit";
        const int64_t duration = 185000 + i * 9000;
        s.artistTopTracks.push_back({id, "qa-video-" + std::to_string(i), titles[i], album, duration, 1000000 - i * 71000, i == 3, art(i)});
        s.albumTracks.push_back({id, "", L"", titles[i], s.artistName, duration, i+1, i == 3, art(i), album});
        s.likedTracks.push_back({id, titles[i], s.artistName, album, L"", duration, art(i), 1730000000+i*86400, 2024, 42-i, 100.+i, L"8A", L"A minor"});
        playlist.tracks.push_back({id, L"", titles[i], s.artistName, album, duration, art(i), i == 3});
        ot::ui::LocalFileTrackState local;
        local.id = id; local.path = (root / L"Music" / L"Electronic" / (std::wstring(titles[i]) + L".flac")).wstring();
        local.title = titles[i]; local.artist = s.artistName; local.album = album; local.coverSource = art(i);
        local.durationMs = duration; s.localFileTracks.push_back(std::move(local));
    }
    s.localPlaylists.push_back(std::move(playlist));
    if (mode == L"playlist") { s.selectedPlaylistId = "qa-playlist"; s.playlistNameInput = L"Coastal Frequencies"; }
    s.artistAlbums = {{"qa-album", L"Glass Meridian", L"2024", art(1)}, {"qa-album-2", L"Night Transit", L"2022", art(2)},
                      {"qa-album-3", L"Saltwater Signals", L"2020", art(3)}};
    s.artistSingles = {{"qa-single", L"Northbound", L"2025", art(4)}};
    s.artistCompilations = {{"qa-compilation", L"Coastal Anthology", L"2023", art(5)}};
    s.artistSimilar = {L"Velvet Current", L"Signal Coast", L"North Passage"};
    s.downloads = {{1, L"Glass Meridian", L"Running", L"FLAC · 24 bit", .63f, true, false},
                   {2, L"Night Transit", L"Completed", L"Saved to Music", 1.f, false, true}};
    const wchar_t* stations[] = {L"Coastline Radio", L"Night Signal FM", L"Ambient Current", L"Deep Orbit", L"Slow Motion Jazz", L"Northline Radio"};
    for (int i = 0; i < 6; ++i) {
        ot::ui::RadioStationUiState r;
        r.id = "station-" + std::to_string(i); r.name = stations[i]; r.country = L"United Kingdom";
        r.tags = i % 2 ? L"Electronic · Ambient" : L"Jazz · Downtempo"; r.bitrate = 192;
        r.favicon = ot::core::toUtf8(art(i));
        s.radioStations.push_back(r);
    }
    ot::ui::ShellState::PodcastShowUiState show;
    show.feedUrl = "https://example.invalid/coast"; show.name = L"The Listening Coast"; show.publisher = L"Northline Audio";
    show.description = L"Conversations about sound, place, and the records that connect them.";
    show.imageUrl = art(3); show.subscribed = true;
    s.podcastShows = {show};
    for (int i = 0; i < 6; ++i) {
        auto item = show; item.feedUrl += std::to_string(i); item.imageUrl = art(i+3);
        item.name = i == 0 ? show.name : stations[i]; item.subscribed = i == 0;
        s.podcastDiscoverShows.push_back(item);
    }
    for (int i = 0; i < 16; ++i) {
        ot::ui::ShellState::PodcastEpisodeUiState ep;
        ep.id = "episode-" + std::to_string(i); ep.showId = show.feedUrl; ep.showName = show.name;
        ep.title = L"Field Notes " + std::to_wstring(i+1) + L" · Sound and Place";
        ep.dateLabel = L"Dec 12, 2026"; ep.durationLabel = L"42 min"; ep.durationMs = 2520000;
        ep.progressMs = i == 0 ? 930000 : 0; ep.completed = i == 1;
        s.podcastEpisodes.push_back(ep);
    }
    if (mode == L"radio-active") {
        s.playbackIsRadio = true; s.nowPlayingTitle = L"Coastline Radio"; s.nowPlayingArtist = L"United Kingdom";
    }
    if (mode == L"podcast-discover") s.podcastTab = 1;
    if (mode == L"podcast-show") s.selectedPodcastFeedUrl = show.feedUrl;
    for (int p = 0; p < 4; ++p) {
        auto& stats = s.listeningStats[p];
        stats.totalPlayedMs = (48+p*23)*3600000LL; stats.streams = 318+p*94;
        stats.distinctTracks = 143+p*20; stats.distinctArtists = 42+p*9;
        for (int i = 0; i < 168; ++i) stats.heatmapMs[i] = ((i*17+p*7)%13)*180000LL;
        for (int i = 0; i < 5; ++i) {
            ot::ui::ListeningStatsRowState row;
            row.title = titles[i]; row.artist = s.artistName; row.streams = 45-i*6; row.coverSource = art(i);
            stats.topTracks.push_back(row); row.title = stations[i]; stats.topArtists.push_back(row);
            row.title = L"Glass Meridian"; stats.topAlbums.push_back(row);
            row.title = i == 0 ? L"Ambient" : i == 1 ? L"Electronic" : i == 2 ? L"Jazz" : i == 3 ? L"Downtempo" : L"House"; stats.topGenres.push_back(row);
        }
    }
    if (mode == L"stats-7d") s.listeningStatsRange = 0;
    if (mode == L"stats-6m") s.listeningStatsRange = 3;
    if (mode == L"stats-all") s.listeningStatsRange = 2;
    if (mode == L"empty" || mode == L"stats-empty") {
        s.downloads.clear(); s.localFileTracks.clear(); s.localFilesFolders.clear();
        s.radioStations.clear(); s.podcastShows.clear(); s.podcastDiscoverShows.clear(); s.podcastEpisodes.clear();
        s.listeningStats = {};
    }
}
}
