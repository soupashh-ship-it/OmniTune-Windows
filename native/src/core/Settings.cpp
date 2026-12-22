#include "core/Settings.h"

#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <initializer_list>

namespace ot::core {

using nlohmann::json;

namespace {

// Defaults transcribed 1:1 from v0.2.1 src/OmniTune.Core/AppSettings.cs (property initialisers), in source order.
const char* kDefaultJson = R"json({
  "volume": 0.7,
  "shuffle": false,
  "repeat": 0,
  "quality": 0,
  "normalizeVolume": true,
  "loudnessTarget": -14,
  "preloadNext": true,
  "eqEnabled": false,
  "eqPreset": "flat",
  "eqGains": [0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
  "eqPreampDb": 0,
  "crossfeed": "off",
  "crossfadeSec": 0,
  "transition": "smart",
  "outputDeviceId": "",
  "outputDeviceName": "",
  "exclusiveAudio": false,
  "musicSpeed": 1.0,
  "podcastSpeed": 1.0,
  "podcastTrimSilence": false,
  "podcastVoiceBoost": false,
  "deviceEqProfiles": {},
  "accentMode": 0,
  "fixedAccent": "#E8E8EB",
  "theme": 0,
  "grain": true,
  "reduceMotion": false,
  "pageTransitions": true,
  "uiZoom": 100,
  "compactLists": false,
  "micaBackdrop": false,
  "themeDark": "dark",
  "themeLight": "light",
  "cornerStyle": "default",
  "cornerRadius": 2,
  "seekWave": true,
  "edgeLight": true,
  "uiFont": "",
  "downloadsDir": "",
  "downloadMp3Kbps": 0,
  "speechDspTotalSavedMs": 0,
  "syncPaused": false,
  "syncOnMetered": false,
  "syncRemoveDropped": false,
  "syncCapGb": 0,
  "syncedCollectionIds": [],
  "audioCacheMb": 1024,
  "lyricsEnabled": true,
  "lyricsInDownloads": true,
  "lyricsTranslate": false,
  "lyricsTranslateTo": "",
  "lyricsRomanize": false,
  "lyricsSources": "betterlyrics,apple,lrclib,spotify,kugou,-netease",
  "scrobbleEnabled": true,
  "discordEnabled": false,
  "discordAppId": "",
  "sponsorBlockEnabled": true,
  "sponsorBlockCategories": "music_offtopic,sponsor,selfpromo,interaction",
  "endlessPlayback": true,
  "smartShuffle": false,
  "tasteModel": true,
  "enhancedCollections": [],
  "altSource": "off",
  "altSourceInstance": "",
  "altSoundCloud": true,
  "openCatalog": "ytmusic",
  "catalogChosen": false,
  "localFolders": [],
  "localView": "songs",
  "localFolder": "",
  "expandedFolders": [],
  "libraryView": {},
  "librarySort": {},
  "listSort": {},
  "friendActivityOpen": false,
  "sidebarWidth": 240.0,
  "sidebarCollapsed": false,
  "sidebarMore": -1,
  "jamName": "",
  "jamBroker": "",
  "newReleaseNotifications": false,
  "artistEvents": true,
  "concertCities": "",
  "remoteEnabled": false,
  "remotePort": 48484,
  "remoteAddress": "",
  "castDevice": "",
  "castDeviceName": "",
  "castDeviceAddress": "",
  "castDeviceKind": "",
  "updateCheck": true,
  "lastUpdateCheck": 0,
  "skippedVersion": "",
  "closeToTray": false,
  "startWithWindows": false,
  "startInTray": false,
  "trayIconMono": false,
  "shortcuts": {},
  "language": "",
  "region": "",
  "window": { "x": -1, "y": -1, "width": 1440, "height": 900, "maximized": false },
  "miniX": -1,
  "miniY": -1,
  "miniMode": "wide",
  "miniOnTop": true,
  "miniPlaces": {},
  "taskbarProgress": true,
  "songNotifications": false,
  "previewMode": "hold",
  "videoQuality": 720,
  "rememberVideoMode": false,
  "videoMode": false,
  "videoOfficial": true,
  "videoOnTop": false,
  "videoX": -1,
  "videoY": -1,
  "videoW": 640,
  "videoH": 360,
  "bpmAnalysis": true,
  "keyNotation": "camelot",
  "trackColumns": "",
  "visualizerMode": "ring",
  "visualizerLyrics": true,
  "proxyMode": "system",
  "proxyHost": "",
  "proxyPort": 0,
  "proxyUser": "",
  "proxyBypassLocal": false,
  "pauseOnDeviceLoss": true,
  "resumeOnDeviceReturn": false,
  "callAction": "none",
  "privateSessionEnds": "6h",
  "privateSessionUntil": 0,
  "supportCardHiddenAt": 0,
  "aiFilter": "off",
  "skipExplicit": false,
  "genreLookup": true,
  "firstRunCompleted": false,
  "activeSpotifyAccountId": "",
  "lastfmUser": "",
  "lastfmEnabled": false,
  "listenBrainzUser": "",
  "listenBrainzEnabled": false,
  "ytmHistoryEnabled": false,
  "ytmSyncEnabled": false,
  "youtubeMaxCookieEnabled": false,
  "customThemeActive": false,
  "remoteWebPlayerEnabled": false
})json";

// RegionInfo.CurrentRegion in v0.2.1: the OS region, not a constant.
std::string sanitizeRegion(std::string value) {
    if (const auto nul = value.find('\0'); nul != std::string::npos) value.resize(nul);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
    return value;
}

std::string currentRegion() {
    wchar_t buf[16]{};
    const int n = ::GetUserDefaultGeoName(buf, 16);
    if (n > 0) {
        buf[15] = L'\0';
        std::string reg = sanitizeRegion(toUtf8(std::wstring_view(buf, ::wcsnlen(buf, 15))));
        if (!reg.empty()) return reg;
    }
    return "US";
}

} // namespace

json Settings::defaults() {
    json d = json::parse(kDefaultJson, nullptr, false);
    if (d.is_discarded()) d = json::object();
    d["region"] = currentRegion();
    return d;
}

json Settings::migrate(json loaded) {
    json out = defaults();
    if (!loaded.is_object()) return out;

    for (auto it = loaded.begin(); it != loaded.end(); ++it) {
        // Keep the caller's value for known keys; unknown keys are dropped, exactly like v0.2.1's
        // JsonSerializer.Deserialize into AppSettings.
        if (out.contains(it.key())) out[it.key()] = it.value();
    }

    // AppSettings.LoadOrCreate: an eqGains list of the wrong length resets to ten zeros.
    const auto gains = out.find("eqGains");
    const bool goodGains = gains != out.end() && gains->is_array() && gains->size() == 10 &&
                           std::all_of(gains->begin(), gains->end(), [](const json& v) { return v.is_number(); });
    if (!goodGains) out["eqGains"] = json::array({0, 0, 0, 0, 0, 0, 0, 0, 0, 0});

    // D9-16: Migrate legacy cornerStyle string to numeric cornerRadius (0-16 px) if cornerRadius was not stored.
    if (!loaded.contains("cornerRadius") && out.contains("cornerStyle") && out["cornerStyle"].is_string()) {
        const std::string cs = out["cornerStyle"].get<std::string>();
        if (cs == "sharp") out["cornerRadius"] = 0;
        else if (cs == "round") out["cornerRadius"] = 8;
        else out["cornerRadius"] = 2;
    }
    if (out.contains("cornerRadius") && out["cornerRadius"].is_number_integer()) {
        out["cornerRadius"] = std::clamp(out["cornerRadius"].get<int>(), 0, 16);
    }

    // Region is machine-derived; an empty stored value means "ask the OS".
    std::string region = out["region"].is_string() ? sanitizeRegion(out["region"].get<std::string>()) : std::string{};
    if (region.empty()) region = currentRegion();
    out["region"] = std::move(region);

    return out;
}

Settings::Settings(const Settings& other) {
    std::lock_guard<std::mutex> lock(other._mutex);
    _doc = other._doc;
    _damaged = other._damaged;
    _corruptBackup = other._corruptBackup;
    _droppedUnknownKeys = other._droppedUnknownKeys;
    _dirtySinceMs.store(other._dirtySinceMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
    _revision.store(other._revision.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

Settings& Settings::operator=(const Settings& other) {
    if (this == &other) return *this;
    std::scoped_lock lock(_mutex, other._mutex);
    _doc = other._doc;
    _damaged = other._damaged;
    _corruptBackup = other._corruptBackup;
    _droppedUnknownKeys = other._droppedUnknownKeys;
    _dirtySinceMs.store(other._dirtySinceMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
    _revision.store(other._revision.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return *this;
}

Settings::Settings(Settings&& other) noexcept {
    std::lock_guard<std::mutex> lock(other._mutex);
    _doc = std::move(other._doc);
    _damaged = other._damaged;
    _corruptBackup = std::move(other._corruptBackup);
    _droppedUnknownKeys = other._droppedUnknownKeys;
    _dirtySinceMs.store(other._dirtySinceMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
    _revision.store(other._revision.load(std::memory_order_relaxed), std::memory_order_relaxed);
}

Settings& Settings::operator=(Settings&& other) noexcept {
    if (this == &other) return *this;
    std::scoped_lock lock(_mutex, other._mutex);
    _doc = std::move(other._doc);
    _damaged = other._damaged;
    _corruptBackup = std::move(other._corruptBackup);
    _droppedUnknownKeys = other._droppedUnknownKeys;
    _dirtySinceMs.store(other._dirtySinceMs.load(std::memory_order_relaxed), std::memory_order_relaxed);
    _revision.store(other._revision.load(std::memory_order_relaxed), std::memory_order_relaxed);
    return *this;
}

bool Settings::loadFrom(const fs::path& file) {
    bool damaged = false;
    std::optional<fs::path> corruptBackup;
    json nextDoc;
    bool ok = false;

    const auto text = readFileUtf8(file);
    if (!text) {
        nextDoc = defaults();
    } else {
        json parsed = json::parse(*text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            damaged = true;
            corruptBackup = backupCorrupt(file);
            Log::warn("Settings", "settings.json was unreadable; backed it up and started from defaults");
            nextDoc = defaults();
        } else {
            nextDoc = migrate(std::move(parsed));
            ok = true;
        }
    }

    {
        std::lock_guard<std::mutex> lock(_mutex);
        _damaged = damaged;
        _corruptBackup = std::move(corruptBackup);
        _droppedUnknownKeys = 0;
        _doc = std::move(nextDoc);
        if (ok) _revision.fetch_add(1, std::memory_order_release);
    }
    return ok;
}

bool Settings::save() const { return saveTo(AppPaths::get().settings); }

bool Settings::saveTo(const fs::path& file) const {
    std::string text;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        text = _doc.dump(2);
    }
    if (!writeFileUtf8(file, text, /*withBom=*/true)) {
        Log::error("Settings", "could not write settings.json");
        return false;
    }
    return true;
}

nlohmann::json Settings::snapshot() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _doc;
}

bool Settings::flag(std::string_view key) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _doc.find(std::string(key));
    return it != _doc.end() && it->is_boolean() ? it->get<bool>() : false;
}

int Settings::integer(std::string_view key) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _doc.find(std::string(key));
    return it != _doc.end() && it->is_number() ? it->get<int>() : 0;
}

float Settings::real(std::string_view key) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _doc.find(std::string(key));
    return it != _doc.end() && it->is_number() ? it->get<float>() : 0.0f;
}

std::string Settings::text(std::string_view key) const {
    std::lock_guard<std::mutex> lock(_mutex);
    const auto it = _doc.find(std::string(key));
    return it != _doc.end() && it->is_string() ? it->get<std::string>() : std::string();
}

void Settings::set(std::string_view key, json value) {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _doc[std::string(key)] = std::move(value);
        _revision.fetch_add(1, std::memory_order_release);
    }
    markDirty();
}

void Settings::markDirty() {
    int64_t expected = 0;
    (void)_dirtySinceMs.compare_exchange_strong(expected, nowUnixMs(), std::memory_order_acq_rel);
}

void Settings::flushIfDirty(int64_t nowMs) {
    const int64_t dirty = _dirtySinceMs.load(std::memory_order_acquire);
    if (dirty == 0 || nowMs - dirty < 500) return;
    _dirtySinceMs.store(0, std::memory_order_release);
    save();
}

Settings& Settings::get() {
    static Settings instance;
    static std::once_flag initFlag;
    std::call_once(initFlag, [] {
        const auto& paths = AppPaths::get();
        paths.ensureCreated();
        if (!instance.loadFrom(paths.settings)) {
            // First run (or a damaged file we already backed up): persist defaults so the app starts consistently.
            instance.saveTo(paths.settings);
        }
    });
    return instance;
}

} // namespace ot::core
