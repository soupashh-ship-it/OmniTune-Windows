// Data directory layout and file names: 1:1 with v0.2.1 src/OmniTune.Core/Storage/AppPaths.cs.
// Resolution order (must not change, user data depends on it): OMNITUNE_DATA_DIR, then portable.txt next to the
// exe (data/ beside it), then %LOCALAPPDATA%\OmniTune.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace ot::core {

namespace fs = std::filesystem;

class AppPaths {
public:
    static const AppPaths& get();

    // Root resolution.
    static fs::path exeDir();
    static fs::path resolveBaseDir();
    static bool isSandboxDataDir();

    // Directories.
    fs::path base;
    fs::path cache;
    fs::path audioCache;
    fs::path imageCache;
    fs::path ytmusicCache;
    fs::path logs;
    fs::path crashes;
    fs::path themes;
    fs::path playlists;
    fs::path podcasts;
    fs::path podcastCache;
    fs::path accounts;
    fs::path creditsCache;
    fs::path songInfoCache;
    fs::path playlistCovers;
    fs::path ruleSourcesCache;
    fs::path autoeqCache;
    fs::path autoeqProfiles;
    fs::path shell;
    fs::path lyricsFiles;
    fs::path lyricsCache;
    fs::path lyricsTranslations;
    fs::path lyricsRomanizations;

    // Base-level JSON state.
    fs::path settings;
    fs::path sync;
    fs::path radio;
    fs::path podcastsState;
    fs::path history;
    fs::path likedTracks;
    fs::path library;
    fs::path queues;
    fs::path matches;
    fs::path lyricsOffsets;
    fs::path recentSearches;
    fs::path blacklist;
    fs::path snooze;
    fs::path ruleLists;
    fs::path homeLayout;
    fs::path bpmCache;
    fs::path bpmStore;
    fs::path autoeqStore;
    fs::path stations;
    fs::path smartLists;
    fs::path ruleSourcesIndex;
    fs::path updateLeftovers;
    fs::path importedSpotifyHistory;
    fs::path importedLastFm;
    fs::path importedListenBrainz;

    // Cache-level JSON state.
    fs::path spotifyHashes;
    fs::path altSourceHealth;
    fs::path sponsorBlockCache;
    fs::path officialVideosCache;
    fs::path artistEventsCache;
    fs::path artistGenres;
    fs::path aiArtistsCache;
    fs::path aiArtistsMeta;
    fs::path contentFilters;

    // DPAPI-protected secrets.
    fs::path scrobbleSecrets;
    fs::path proxySecrets;
    fs::path remoteSecrets;
    fs::path ytmSecrets;
    fs::path jam;
    fs::path jamHostDat;
    fs::path jamGuestDat;
    fs::path blends;

    // Per-account state (accounts/<sanitized id>/<file> when an id is given, else base/<file>).
    static std::wstring sanitizeAccountId(std::wstring_view accountId);
    fs::path accountFile(std::wstring_view accountId, std::wstring_view fileName) const;
    fs::path spotifyAccountFile(std::wstring_view accountId) const;

    fs::path activeHistory(std::wstring_view accountId) const { return accountFile(accountId, L"history.json"); }
    fs::path activeBlacklist(std::wstring_view accountId) const { return accountFile(accountId, L"blacklist.json"); }
    fs::path activeSnooze(std::wstring_view accountId) const { return accountFile(accountId, L"snooze.json"); }
    fs::path activeHomeLayout(std::wstring_view accountId) const { return accountFile(accountId, L"homelayout.json"); }
    fs::path activeNewReleases(std::wstring_view accountId) const { return accountFile(accountId, L"new-releases.json"); }

    static fs::path defaultDownloadsDir();
    void ensureCreated() const;

private:
    AppPaths();
};

} // namespace ot::core
