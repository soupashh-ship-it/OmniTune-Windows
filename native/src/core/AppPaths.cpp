#include "core/AppPaths.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cwctype>

namespace ot::core {

namespace {

std::wstring envVar(const wchar_t* name) {
    DWORD n = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return {};
    std::wstring value(n, L'\0');
    DWORD written = ::GetEnvironmentVariableW(name, value.data(), n);
    value.resize(written);
    return value;
}

std::wstring trim(std::wstring s) {
    const auto notSpace = [](wchar_t c) { return !std::iswspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

fs::path localAppData() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        fs::path p(raw);
        ::CoTaskMemFree(raw);
        return p;
    }
    if (raw) ::CoTaskMemFree(raw);
    return fs::temp_directory_path();
}

fs::path myMusic() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_Music, 0, nullptr, &raw)) && raw) {
        fs::path p(raw);
        ::CoTaskMemFree(raw);
        return p;
    }
    if (raw) ::CoTaskMemFree(raw);
    return fs::temp_directory_path();
}

} // namespace

fs::path AppPaths::exeDir() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return fs::current_path();
        if (n < buf.size()) {
            buf.resize(n);
            break;
        }
        buf.resize(buf.size() * 2);   // truncated: grow and retry
    }
    return fs::path(buf).parent_path();
}

fs::path AppPaths::resolveBaseDir() {
    const std::wstring env = trim(envVar(L"OMNITUNE_DATA_DIR"));
    if (!env.empty()) return fs::path(env);

    const fs::path exe = exeDir();
    std::error_code ec;
    if (fs::exists(exe / L"portable.txt", ec)) return exe / L"data";

    return localAppData() / L"OmniTune";
}

bool AppPaths::isSandboxDataDir() {
    return !trim(envVar(L"OMNITUNE_DATA_DIR")).empty();
}

const AppPaths& AppPaths::get() {
    static const AppPaths instance;
    return instance;
}

AppPaths::AppPaths() {
    base = resolveBaseDir();

    auto under = [this](const wchar_t* rel) { return base / rel; };

    cache = under(L"cache");
    audioCache = cache / L"audio";
    imageCache = cache / L"images";
    ytmusicCache = cache / L"ytmusic";
    logs = under(L"logs");
    crashes = under(L"crashes");
    themes = under(L"themes");
    playlists = under(L"playlists");
    podcasts = under(L"podcasts");
    podcastCache = cache / L"podcasts";
    accounts = under(L"accounts");
    creditsCache = cache / L"credits";
    songInfoCache = cache / L"songinfo";
    playlistCovers = under(L"playlist-covers");
    ruleSourcesCache = under(L"rule-sources");
    autoeqCache = cache / L"autoeq";
    autoeqProfiles = under(L"autoeq");
    shell = under(L"shell");
    lyricsFiles = under(L"lyrics");
    lyricsCache = cache / L"lyrics";
    lyricsTranslations = cache / L"lyrics-translations";
    lyricsRomanizations = cache / L"lyrics-romanizations";

    settings = under(L"settings.json");
    sync = under(L"sync.json");
    radio = under(L"radio.json");
    podcastsState = podcasts / L"podcasts.json";
    history = under(L"history.json");
    likedTracks = under(L"liked_tracks.json");
    library = under(L"library.json");
    queues = under(L"queues.json");
    matches = under(L"matches.json");
    lyricsOffsets = under(L"lyrics-offsets.json");
    recentSearches = under(L"recent_searches.json");
    blacklist = under(L"blacklist.json");
    snooze = under(L"snooze.json");
    ruleLists = under(L"rulelists.json");
    homeLayout = under(L"homelayout.json");
    bpmCache = under(L"bpm_key_cache.json");
    bpmStore = under(L"bpm.json");
    autoeqStore = under(L"autoeq.json");
    stations = under(L"stations.json");
    smartLists = under(L"smart-lists.json");
    ruleSourcesIndex = under(L"rule-sources.json");
    updateLeftovers = under(L"update-leftovers.txt");
    importedSpotifyHistory = under(L"history-imported.json");
    importedLastFm = under(L"history-lastfm.json");
    importedListenBrainz = under(L"history-listenbrainz.json");

    spotifyHashes = cache / L"spotify_hashes.json";
    altSourceHealth = cache / L"altsource-health.json";
    sponsorBlockCache = cache / L"sponsorblock.json";
    officialVideosCache = cache / L"officialvideos.json";
    artistEventsCache = cache / L"artist-events.json";
    artistGenres = cache / L"artist-genres.json";
    aiArtistsCache = cache / L"ai-artists.txt";
    aiArtistsMeta = cache / L"ai-artists.json";
    contentFilters = under(L"content-filters.json");

    scrobbleSecrets = under(L"scrobble.dat");
    proxySecrets = under(L"proxy.dat");
    remoteSecrets = under(L"remote.dat");
    ytmSecrets = under(L"ytm.dat");
    jam = under(L"jam.json");
    jamHostDat = under(L"jam-host.dat");
    jamGuestDat = under(L"jam-guest.dat");
    blends = under(L"blends.dat");
}

std::wstring AppPaths::sanitizeAccountId(std::wstring_view accountId) {
    // v0.2.1: keep [A-Za-z0-9_-], map everything else to '_'.
    std::wstring out;
    out.reserve(accountId.size());
    for (const wchar_t c : accountId) {
        const bool ok = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_' ||
                        c == L'-';
        out.push_back(ok ? c : L'_');
    }
    return out;
}

fs::path AppPaths::accountFile(std::wstring_view accountId, std::wstring_view fileName) const {
    if (accountId.empty()) return base / std::wstring(fileName);
    fs::path dir = accounts / sanitizeAccountId(accountId);
    std::error_code ec;
    fs::create_directories(dir, ec);   // v0.2.1 creates on demand
    return dir / std::wstring(fileName);
}

fs::path AppPaths::spotifyAccountFile(std::wstring_view accountId) const {
    return accountFile(accountId, L"spotify.dat");
}

fs::path AppPaths::defaultDownloadsDir() {
    return myMusic() / L"OmniTune";
}

void AppPaths::ensureCreated() const {
    std::error_code ec;
    for (const fs::path* dir : {&base, &cache, &audioCache, &imageCache, &ytmusicCache, &logs, &crashes, &themes,
                                &playlists, &podcasts, &podcastCache, &accounts, &creditsCache, &songInfoCache,
                                &playlistCovers, &ruleSourcesCache, &autoeqCache, &autoeqProfiles}) {
        fs::create_directories(*dir, ec);
    }
}

} // namespace ot::core
