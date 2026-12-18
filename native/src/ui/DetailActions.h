#pragma once
#include "ui/Shell.h"
#include "ui/TrackTable.h"

namespace ot::ui::detail {
inline void enableDetailInfo(TrackTable& table, ShellState& state) {
    table.onTrackInfo = [&state](const TrackTableRow& row) {
        state.trackInfoTitle = row.title;
        state.trackInfoArtist = row.artist;
        state.trackInfoAlbum = row.album;
        state.trackInfoCover = row.cover;
        state.trackInfoPath = row.localPath;
        state.trackInfoDurationMs = row.durationMs;
        state.trackInfoBpm = row.bpm;
        state.trackInfoBackRoute = state.route;
        state.trackInfoSelected = true;
        state.requestOpenTrackInfo = true;
        state.route = Route::TrackInfo;
    };
}
}
