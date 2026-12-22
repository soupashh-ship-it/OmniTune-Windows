// Komut paleti (Ctrl+K). See CommandPalette.h.
#include "app/CommandPalette.h"

#include "app/Commands.h"
#include "app/Shortcuts.h"
#include "core/AppPaths.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/Util.h"
#include "gfx/CoverImageCache.h"
#include "gfx/Text.h"
#include "ui/Acrylic.h"
#include "ui/Anim.h"
#include "ui/Canvas.h"
#include "ui/Popups.h"
#include "ui/Shell.h"
#include "ui/TextBox.h"
#include "ui/Tokens.h"
#include "ui/Window.h"
#include "ytmusic/YtMusic.h"

#include <YoutubeExplode/Exceptions.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace ot::app {

namespace {

namespace type = gfx::type;
using ui::accent;
using ui::Canvas;
using ui::colors;
using ui::Point;
using ui::Rect;
using ui::radii;
using json = nlohmann::json;

constexpr float kPanelW = 640, kPad = 12, kRowH = 48, kHeaderH = 30, kFooterH = 34, kSearchH = 48;
constexpr size_t kMaxRecent = 8;

enum class Group { Recent, Commands, Library, Songs, Albums, Artists };

bool useCatalogTranslation() {
    const auto& i18n = core::I18n::get();
    // I18n populates _strings with en.json even when _current == "tr"; keep Turkish literals verbatim under "tr".
    return i18n.catalogLoaded() && i18n.current() != "tr";
}

std::wstring trW(const char* turkishUtf8) {
    const auto& i18n = core::I18n::get();
    const std::string text = useCatalogTranslation() ? i18n.tr(turkishUtf8)
                                                     : core::I18n::applyBrand(std::string(turkishUtf8));
    return core::toWide(text);
}

std::wstring trFmt(const char* turkishUtf8, const std::vector<std::wstring>& wideArgs) {
    std::vector<std::string> utf8Args;
    utf8Args.reserve(wideArgs.size());
    for (const auto& w : wideArgs) utf8Args.push_back(core::toUtf8(w));
    if (useCatalogTranslation()) return core::toWide(core::I18n::get().tr(turkishUtf8, utf8Args));
    std::string text = core::I18n::applyBrand(std::string(turkishUtf8));
    size_t pos = 0;
    for (const auto& arg : utf8Args) {
        const size_t at = text.find("{}", pos);
        if (at == std::string::npos) break;
        text.replace(at, 2, arg);
        pos = at + arg.size();
    }
    return core::toWide(text);
}

std::wstring trPluralSongs(int count) {
    if (useCatalogTranslation()) return core::toWide(core::I18n::get().plural("{} şarkı", count));
    return std::to_wstring(count) + L" şarkı";
}

std::wstring groupLabel(Group g) {
    switch (g) {
    case Group::Recent: return trW("SON KULLANILANLAR");
    case Group::Commands: return trW("KOMUTLAR");
    case Group::Library: return trW("KİTAPLIĞIN");
    case Group::Songs: return trW("ŞARKILAR");
    case Group::Albums: return trW("ALBÜMLER");
    case Group::Artists: return trW("SANATÇILAR");
    default: return {};
    }
}

struct Item {
    Group group = Group::Commands;
    std::string key;              // identity in palette-recent.json: "action:<id>", "settings:<id>", "track:<id>", ...
    std::wstring title, subtitle;
    std::wstring foldedTitle, foldedAll;
    std::string icon;             // drawn when there is no art (verified against assets/icons/*.svg)
    std::string imageUrl;
    bool round = false;           // circular crop for artist pictures
    std::wstring hint;            // right side: live shortcut hint
    std::function<void(bool alt)> run;
    json recent;                  // JSON payload to rebuild recent picks
    int score = 0;
};

CommandPaletteHost& host() {
    static CommandPaletteHost h;
    return h;
}

void notifyMainWindow() {
    if (host().invalidateMainWindow) host().invalidateMainWindow();
}

void toastMsg(std::wstring msg, ui::ToastSeverity sev = ui::ToastSeverity::Info) {
    if (host().window) {
        ui::Toasts::show(host().window, std::move(msg), sev);
        return;
    }
    if (host().state) {
        const auto kind = sev == ui::ToastSeverity::Error   ? ui::ToastKind::Error
                        : sev == ui::ToastSeverity::Success ? ui::ToastKind::Success
                                                            : ui::ToastKind::Info;
        ui::pushToast(*host().state, kind, std::move(msg), core::nowUnixMs());
    }
}

void navigateRoute(ui::Route route) {
    if (!host().state) return;
    host().state->route = route;
    if (route == ui::Route::Search) host().state->searchFocused = true;
    if (route == ui::Route::Profile && host().state->profileName.empty() && !host().state->profileLoading)
        host().state->requestLoadProfile = true;
    if (route == ui::Route::YearReview) host().state->requestOpenYearReview = true;
    notifyMainWindow();
}

// ---- Recent picks (palette-recent.json) ----

std::filesystem::path recentFile() {
    return core::AppPaths::resolveBaseDir() / L"palette-recent.json";
}

std::optional<json> g_recentCache;
std::filesystem::path g_recentCachePath;

const json& loadRecent() {
    const std::filesystem::path path = recentFile();
    if (g_recentCache.has_value() && g_recentCachePath == path) return *g_recentCache;
    const auto bytes = core::readFileUtf8(path);
    json j = bytes ? json::parse(*bytes, nullptr, false) : json::array();
    if (!j.is_array()) j = json::array();
    g_recentCachePath = path;
    g_recentCache = std::move(j);
    return *g_recentCache;
}

void saveRecent(const json& list) {
    core::writeFileUtf8(recentFile(), list.dump(-1, ' ', false, json::error_handler_t::replace), false);
}

void remember(const Item& it) {
    if (it.recent.is_null() || it.key.empty()) return;
    const json& list = loadRecent();
    json out = json::array();
    out.push_back(it.recent);
    for (const auto& e : list) {
        if (!e.is_object()) continue;
        const auto keyIt = e.find("key");
        if (keyIt == e.end() || !keyIt->is_string()) continue;
        if (keyIt->get_ref<const std::string&>() != it.key && out.size() < kMaxRecent) out.push_back(e);
    }
    g_recentCachePath = recentFile();
    g_recentCache = out;
    saveRecent(*g_recentCache);
}

json trackToJson(const catalog::Track& t) {
    json artists = json::array();
    for (const auto& a : t.artists) artists.push_back({{"id", a.id}, {"name", a.name}});
    json images = json::array();
    for (const auto& img : t.album.images) images.push_back({{"url", img.url}, {"w", img.width}, {"h", img.height}});
    return json{
        {"id", t.id},
        {"videoId", t.videoId},
        {"localPath", t.localPath},
        {"name", t.name},
        {"durationMs", t.durationMs},
        {"artists", std::move(artists)},
        {"album", {{"id", t.album.id}, {"name", t.album.name}, {"images", std::move(images)}}},
    };
}

std::string jsonStr(const json& j, const char* key) {
    const auto it = j.find(key);
    return (it != j.end() && it->is_string()) ? it->get<std::string>() : std::string{};
}

int jsonInt(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number_integer()) return 0;
    const auto v = it->get<int64_t>();
    return static_cast<int>(std::clamp<int64_t>(v, 0, (std::numeric_limits<int>::max)()));
}

catalog::Track trackFromJson(const json& j) {
    catalog::Track t;
    if (!j.is_object()) return t;
    t.id = jsonStr(j, "id");
    t.videoId = jsonStr(j, "videoId");
    t.localPath = jsonStr(j, "localPath");
    t.name = jsonStr(j, "name");
    t.durationMs = jsonInt(j, "durationMs");
    if (const auto artistsIt = j.find("artists"); artistsIt != j.end() && artistsIt->is_array()) {
        for (const auto& a : *artistsIt) {
            if (!a.is_object()) continue;
            catalog::ArtistRef ref{jsonStr(a, "id"), jsonStr(a, "name")};
            if (!ref.name.empty() || !ref.id.empty()) t.artists.push_back(std::move(ref));
        }
    }
    if (const auto albIt = j.find("album"); albIt != j.end() && albIt->is_object()) {
        const auto& a = *albIt;
        t.album.id = jsonStr(a, "id");
        t.album.name = jsonStr(a, "name");
        if (const auto imgsIt = a.find("images"); imgsIt != a.end() && imgsIt->is_array()) {
            for (const auto& im : *imgsIt) {
                if (im.is_object()) t.album.images.push_back({jsonStr(im, "url"), jsonInt(im, "w"), jsonInt(im, "h")});
            }
        }
    }
    return t;
}

// ---- Item builders ----

Item makeItem(Group g, std::string key, std::wstring title, std::wstring subtitle) {
    Item it;
    it.group = g;
    it.key = std::move(key);
    it.title = std::move(title);
    it.subtitle = std::move(subtitle);
    it.foldedTitle = shortcuts::fold(it.title);
    it.foldedAll = shortcuts::fold(it.title + L" " + it.subtitle);
    it.recent = json{{"key", it.key}};
    return it;
}

std::string imageOf(const std::vector<catalog::Image>& images) {
    const auto* img = catalog::pickImage(images, 64);
    return img ? img->url : std::string{};
}

std::wstring artistsOf(const std::vector<catalog::ArtistRef>& artists) {
    std::wstring s;
    for (const auto& a : artists) {
        if (a.name.empty()) continue;
        if (!s.empty()) s += L", ";
        s += core::toWide(a.name);
    }
    return s;
}

Item trackItem(const catalog::Track& t, Group g) {
    const std::string artistUtf8 = t.artistLine();
    const std::wstring sub = artistUtf8.empty() ? std::wstring(trW("Şarkı"))
                                                : trFmt("Şarkı · {}", {core::toWide(artistUtf8)});
    const std::string idPart = !t.videoId.empty() ? t.videoId : (!t.id.empty() ? t.id : t.name);
    Item it = makeItem(g, "track:" + idPart, core::toWide(t.name), sub);
    it.imageUrl = !t.localPath.empty() ? t.localPath : imageOf(t.album.images);
    it.icon = "music-note";
    it.run = [t](bool alt) {
        if (host().onTrackAction) {
            host().onTrackAction(t, alt);
            if (alt) toastMsg(trW("Sıraya eklendi"));
            notifyMainWindow();
            return;
        }
        if (!host().state) return;
        if (alt) {
            host().state->requestQueueVideoId = t.videoId;
            host().state->requestQueueVideoTitle = core::toWide(t.name);
            host().state->requestQueueVideoArtist = core::toWide(t.artistLine());
            host().state->requestQueueVideoDurationMs = t.durationMs;
            toastMsg(trW("Sıraya eklendi"));
        } else {
            host().state->requestPlayTrack.active = true;
            host().state->requestPlayTrack.trackId = t.id;
            host().state->requestPlayTrack.videoId = t.videoId;
            host().state->requestPlayTrack.localPath = core::toWide(t.localPath);
            host().state->requestPlayTrack.title = core::toWide(t.name);
            host().state->requestPlayTrack.artist = core::toWide(t.artistLine());
            host().state->requestPlayTrack.album = core::toWide(t.album.name);
            host().state->requestPlayTrack.coverSource = core::toWide(imageOf(t.album.images));
            host().state->requestPlayTrack.durationMs = t.durationMs;
        }
        notifyMainWindow();
    };
    it.recent = json{{"key", it.key}, {"kind", "track"}, {"track", trackToJson(t)}};
    return it;
}

Item albumItem(const std::string& id, const std::wstring& name, const std::wstring& artists, std::string image, Group g) {
    Item it = makeItem(g, "album:" + id, name,
                       artists.empty() ? std::wstring(trW("Albüm")) : trFmt("Albüm · {}", {artists}));
    it.imageUrl = std::move(image);
    it.icon = "album";
    it.run = [id, name](bool alt) {
        if (host().onAlbumAction) {
            host().onAlbumAction(id, name, alt);
            notifyMainWindow();
            return;
        }
        if (!host().state) return;
        host().state->route = ui::Route::Album;
        host().state->albumName = name;
        host().state->requestOpenAlbumId = id;
        if (alt) host().state->requestQueueAlbumAll = true;
        notifyMainWindow();
    };
    it.recent = json{{"key", it.key}, {"kind", "album"}, {"id", id}, {"t", core::toUtf8(name)},
                     {"s", core::toUtf8(artists)}, {"img", it.imageUrl}};
    return it;
}

Item artistItem(const std::string& id, const std::wstring& name, std::string image, Group g) {
    Item it = makeItem(g, "artist:" + id, name, trW("Sanatçı"));
    it.imageUrl = std::move(image);
    it.icon = "artist";
    it.round = true;
    it.run = [id, name](bool) {
        if (host().onArtistAction) {
            host().onArtistAction(id, name);
            notifyMainWindow();
            return;
        }
        if (!host().state) return;
        host().state->route = ui::Route::Artist;
        host().state->artistName = name;
        host().state->requestOpenArtistId = id;
        notifyMainWindow();
    };
    it.recent = json{{"key", it.key}, {"kind", "artist"}, {"id", id}, {"t", core::toUtf8(name)}, {"img", it.imageUrl}};
    return it;
}

Item playlistItem(const std::string& id, const std::wstring& name, const std::wstring& sub, std::string image, bool liked) {
    Item it = makeItem(Group::Library, liked ? std::string("liked") : "playlist:" + id, name, sub);
    it.imageUrl = liked ? std::string{} : std::move(image);
    it.icon = liked ? "heart" : "playlist";
    it.run = [id, liked](bool alt) {
        if (liked) {
            if (host().onLikedAction) {
                host().onLikedAction(alt);
            } else if (host().state) {
                host().state->route = ui::Route::LikedSongs;
            }
        } else {
            if (host().onPlaylistAction) {
                host().onPlaylistAction(id, alt);
            } else if (host().state) {
                host().state->selectedPlaylistId = id;
                const auto selected = std::find_if(host().state->localPlaylists.begin(),
                    host().state->localPlaylists.end(),
                    [&](const auto& playlist) { return playlist.id == id; });
                host().state->selectedPlaylistIndex = selected == host().state->localPlaylists.end()
                    ? 0 : static_cast<std::size_t>(selected - host().state->localPlaylists.begin());
                host().state->route = ui::Route::Playlists;
            }
        }
        notifyMainWindow();
    };
    it.recent = liked ? json{{"key", it.key}}
                      : json{{"key", it.key}, {"kind", "playlist"}, {"id", id}, {"t", core::toUtf8(name)},
                             {"img", it.imageUrl}};
    return it;
}

Item commandItem(std::string key, std::wstring title, std::wstring subtitle, std::string icon, std::function<void()> fn) {
    Item it = makeItem(Group::Commands, std::move(key), std::move(title), std::move(subtitle));
    it.icon = std::move(icon);
    it.run = [fn = std::move(fn)](bool) {
        if (fn) fn();
        notifyMainWindow();
    };
    return it;
}

std::vector<Item> staticItems() {
    std::vector<Item> items;

    // 1. All shortcut actions (including OT-only go-new-releases, friend-activity, listen-together) with live key hints.
    for (const auto& a : shortcuts::actions()) {
        if ((a.flags & shortcuts::kGlobalOnly) || std::string_view(a.id) == "command-palette") continue;
        const std::string id(a.id);
        Item it = commandItem("action:" + id, a.name(), shortcuts::categoryName(a.category), a.icon,
                              [id] { commands::run(id); });
        it.hint = commands::shortcutHint(id);
        items.push_back(std::move(it));
    }

    // 2. Additional OT routes that do not have dedicated entries in shortcuts::actions().
    struct ExtraRoute {
        const char* key;
        ui::Route route;
        const wchar_t* title;
        const wchar_t* subtitle;
        const char* icon;
    };
    static constexpr ExtraRoute extraRoutes[] = {
        {"route:radio", ui::Route::Radio, L"Radio / Stations", L"Pages · Live stations", "radio"},
        {"route:social", ui::Route::Social, L"Listen Together & Blends", L"Pages · Social jam & taste blends", "users"},
        {"route:playlists", ui::Route::Playlists, L"Playlists", L"Pages · Local playlists", "playlist"},
        {"route:equalizer", ui::Route::Equalizer, L"Equalizer", L"Pages · EQ & AutoEq", "equalizer"},
        {"route:theme-studio", ui::Route::ThemeStudio, L"Theme Studio", L"Pages · Appearance", "palette"},
        {"route:sync-studio", ui::Route::SyncStudio, L"Sync Studio", L"Pages · Lyrics timing", "clock"},
        {"route:podcasts", ui::Route::Podcasts, L"Podcasts", L"Pages · Podcasts", "podcast"},
        {"route:smart-lists", ui::Route::SmartLists, L"Smart Lists", L"Pages · Dynamic playlists", "playlist"},
        {"route:station-mix", ui::Route::StationMix, L"StationMix", L"Pages · Radio mix builder", "radio"},
        {"route:year-review", ui::Route::YearReview, L"Year Review", L"Pages · Annual stats", "sparkle"},
        {"route:profile", ui::Route::Profile, L"Profile", L"Pages · Spotify profile", "user"},
    };
    for (const auto& er : extraRoutes) {
        const ui::Route route = er.route;
        items.push_back(commandItem(er.key, er.title, er.subtitle, er.icon, [route] { navigateRoute(route); }));
    }

    // 2b. Wave 3B (D1-18): Complete Command Palette quick actions.
    items.push_back(commandItem("action:open-cast", L"Cast to Device", L"Devices · Chromecast & DLNA", "cast", [] {
        if (host().state) ui::openShellOverlay(*host().state, ui::ShellOverlayId::CastPicker);
    }));
    items.push_back(commandItem("action:private-session", L"Toggle Private Session", L"Privacy · Pause history & scrobbling", "shield", [] {
        if (host().state) host().state->requestTogglePrivateSession = true;
    }));
    items.push_back(commandItem("action:customize-home", L"Customize Home", L"Home · Reorder & toggle shelves", "sliders", [] {
        if (host().state) {
            host().state->route = ui::Route::Home;
            host().state->homeCustomizeOpen = true;
        }
    }));
    items.push_back(commandItem("action:lyrics-sync", L"Lyrics Sync Offset", L"Lyrics · Adjust timing in Sync Studio", "clock", [] {
        navigateRoute(ui::Route::SyncStudio);
    }));
    items.push_back(commandItem("action:lyrics-search", L"Search Lyrics / Wrong Lyrics", L"Lyrics · Pick or import .lrc", "search", [] {
        if (host().state) host().state->requestOpenLyricsPicker = true;
    }));

    // 3. Settings deep links (matching Shell::scrollSettingsToCard ids).
    const std::pair<const char*, std::wstring> settingsCards[] = {
        {"connections", trW("Bağlantılar: Last.fm, ListenBrainz, Discord")},
        {"proxy", L"Proxy & Network"},
        {"podcasts", L"Podcast Settings"},
        {"sync", L"Offline & Sync"},
        {"storage", L"Storage & Cache"},
        {"catalog", trW("Katalog")},
        {"remote", L"Remote Notifications & Control"},
        {"filters", trW("İçerik filtreleri")},
        {"video", L"Video Playback Settings"},
        {"lyrics", trW("Şarkı sözü kaynakları")},
        {"remote-server", trW("Telefondan kumanda")},
        {"about", L"About & Updates"},
    };
    for (const auto& [cardId, label] : settingsCards) {
        const std::string cid(cardId);
        items.push_back(commandItem("settings:" + cid, label, trW("Ayarlar"), "settings", [cid] {
            if (host().onOpenSettingsCard) host().onOpenSettingsCard(cid);
            else if (host().state) {
                if (!ui::scrollSettingsToCard(*host().state, cid)) host().state->route = ui::Route::Settings;
            }
        }));
    }

    // 4. Themes & mode commands.
    auto setMode = [](int mode) {
        if (host().onSetThemeMode) host().onSetThemeMode(mode);
        else if (host().state) {
            host().state->themeMode = mode;
            host().state->requestThemeChange = true;
        }
    };
    items.push_back(commandItem("theme:dark", trW("Koyu tema"), trW("Görünüm"), "palette", [setMode] { setMode(0); }));
    items.push_back(commandItem("theme:light", trW("Açık tema"), trW("Görünüm"), "palette", [setMode] { setMode(1); }));
    items.push_back(commandItem("theme:system", trW("Sistem teması"), trW("Görünüm"), "palette", [setMode] { setMode(2); }));

    struct PresetEntry { const char* id; const wchar_t* name; bool light; };
    for (const auto& p : {
             PresetEntry{"amoled", L"AMOLED Dark", false},
             PresetEntry{"graphite", L"Graphite Dark", false},
             PresetEntry{"nocturne-volt", L"Nocturne Volt", false},
             PresetEntry{"nord", L"Nord Dark", false},
             PresetEntry{"sepia", L"Sepia Dark", false},
             PresetEntry{"pastel", L"Pastel Light", true},
             PresetEntry{"snow", L"Snow Light", true},
         }) {
        const std::string presetId(p.id);
        const bool light = p.light;
        items.push_back(commandItem("theme-preset:" + presetId, std::wstring(L"Theme: ") + p.name, trW("Görünüm"),
                                    "palette", [presetId, light] {
                                        if (host().onSelectThemePreset) host().onSelectThemePreset(presetId, light);
                                        else if (host().state) {
                                            if (light) host().state->themeLight = presetId;
                                            else host().state->themeDark = presetId;
                                            host().state->themeMode = light ? 1 : 0;
                                            host().state->requestThemeChange = true;
                                        }
                                    }));
    }

    // 5. Queue / Playlist / App commands.
    items.push_back(commandItem("cmd:new-playlist", trW("Yeni çalma listesi"), trW("Kitaplık"), "plus", [] {
        if (!host().state) return;
        host().state->route = ui::Route::Playlists;
        host().state->playlistNameFocused = true;
    }));
    if (const auto* s = host().state) {
        if (!s->queueRows.empty()) {
            items.push_back(commandItem("cmd:clear-queue", trW("Çalma sırasını temizle"), trW("Oynatma"), "trash", [] {
                if (host().state) host().state->requestClearQueue = true;
            }));
        }
        const bool jamGuestLocked = s->jamActive && !s->jamIsHost;
        if (!jamGuestLocked) {
            items.push_back(commandItem("cmd:new-queue", L"New Queue", L"Queue", "queue", [] {
                if (host().state) host().state->requestCreateQueue = true;
            }));
            if (s->queueRows.size() > 1) {
                items.push_back(commandItem("cmd:move-upcoming-queue", L"Move Upcoming to New Queue", L"Queue", "queue", [] {
                    if (host().state) host().state->requestMoveUpcomingToNewQueue = true;
                }));
            }
            items.push_back(commandItem("cmd:rename-queue", L"Rename Current Queue", L"Queue", "queue", [] {
                if (host().state) host().state->requestRenameQueue = true;
            }));
            if (s->queueNames.size() > 1) {
                items.push_back(commandItem("cmd:delete-queue", L"Delete Current Queue", L"Queue", "trash", [] {
                    if (host().state) host().state->requestDeleteQueueIndex = host().state->activeQueueIndex;
                }));
                for (size_t qi = 0; qi < s->queueNames.size(); ++qi) {
                    if (static_cast<int>(qi) == s->activeQueueIndex) continue;
                    const std::string qName = s->queueNames[qi];
                    items.push_back(commandItem("cmd:switch-queue:" + std::to_string(qi),
                                                L"Switch Queue: " + core::toWide(qName), L"Queue", "queue", [qi] {
                                                    if (host().state) host().state->requestSwitchQueueIndex = static_cast<int>(qi);
                                                }));
                }
            }
        }
    }
    if (host().state) {
        items.push_back(commandItem("cmd:match-picker", L"Wrong match? Change YouTube source", L"Playback", "video", [] {
            if (host().state) host().state->requestOpenMatchPicker = true;
        }));
        items.push_back(commandItem("cmd:import-dialog", L"Import Library / Spotify ZIP / Playlist", L"Library", "download", [] {
            if (host().state) {
                host().state->importDialogTitle.clear();
                host().state->importDialogSummary.clear();
                host().state->importDialogDetail.clear();
                host().state->importDialogError = false;
                ui::openShellOverlay(*host().state, ui::ShellOverlayId::ImportDialog);
            }
        }));
        items.push_back(commandItem("cmd:export-queue", L"Export Queue to Playlist File", L"Queue", "share", [] {
            if (host().state) {
                host().state->requestExportSource = "queue";
                host().state->requestExportPlaylist = true;
            }
        }));
    }
    if (host().onQuitApp) {
        items.push_back(commandItem("cmd:quit", trW("OmniTune'dan çık"), trW("Uygulama"), "logout", [] {
            if (host().onQuitApp) host().onQuitApp();
        }));
    }

    // 6. User's library (local & instant): Liked Songs, playlists, smart lists, saved albums/artists, and tracks.
    if (const auto* s = host().state) {
        items.push_back(playlistItem("", trW("Beğenilen Şarkılar"),
                                     trFmt("Çalma listesi · {}", {trPluralSongs(static_cast<int>(s->likedTracks.size()))}),
                                     {}, true));
        for (const auto& p : s->localPlaylists) {
            const std::wstring sub = trFmt("Çalma listesi · {}", {trPluralSongs(static_cast<int>(p.tracks.size()))});
            items.push_back(playlistItem(p.id, p.name, sub, core::toUtf8(p.coverPath), false));
        }
        for (const auto& l : s->smartRuleLists) {
            Item it = makeItem(Group::Library, "smart:" + l.id, core::toWide(l.name), L"Smart List");
            it.icon = "playlist";
            it.run = [](bool) { navigateRoute(ui::Route::SmartLists); };
            items.push_back(std::move(it));
        }

        // Saved albums & followed/known artists aggregated cleanly from local library + listening history.
        std::set<std::wstring> seenAlbums, seenArtists;
        auto pushLibraryAlbum = [&](const std::wstring& album, const std::wstring& artist, const std::wstring& cover) {
            if (album.empty() || !seenAlbums.insert(shortcuts::fold(album)).second) return;
            items.push_back(albumItem("lib-album:" + core::toUtf8(album), album, artist, core::toUtf8(cover), Group::Library));
        };
        auto pushLibraryArtist = [&](const std::wstring& artist, const std::wstring& cover) {
            if (artist.empty() || !seenArtists.insert(shortcuts::fold(artist)).second) return;
            items.push_back(artistItem("lib-artist:" + core::toUtf8(artist), artist, core::toUtf8(cover), Group::Library));
        };

        std::set<std::wstring> seenTrackKeys;
        auto pushLibraryTrack = [&](const std::string& id, const std::wstring& title, const std::wstring& artist,
                                    const std::wstring& album, const std::wstring& localPath,
                                    const std::wstring& coverSource, int64_t durationMs) {
            if (title.empty()) return;
            const std::wstring dedupe = shortcuts::fold(title + L"|" + artist);
            if (!seenTrackKeys.insert(dedupe).second) return;
            catalog::Track t;
            t.id = id;
            t.localPath = core::toUtf8(localPath);
            t.name = core::toUtf8(title);
            if (!artist.empty()) t.artists.push_back({"", core::toUtf8(artist)});
            t.album.name = core::toUtf8(album);
            if (!coverSource.empty()) t.album.images.push_back({core::toUtf8(coverSource), 64, 64});
            t.durationMs = static_cast<int>(std::clamp<int64_t>(durationMs, 0, (std::numeric_limits<int>::max)()));
            items.push_back(trackItem(t, Group::Library));
            pushLibraryAlbum(album, artist, coverSource);
            pushLibraryArtist(artist, coverSource);
        };

        for (const auto& t : s->likedTracks)
            pushLibraryTrack(t.id, t.title, t.artist, t.album, t.localPath, t.coverSource, t.durationMs);
        for (const auto& h : s->libraryHistory)
            pushLibraryTrack(h.id, h.track, h.artist, h.album, h.localPath, h.coverSource, h.durationMs);
    }

    return items;
}

// Rebuilds a recent entry from its live static match or stored JSON snapshot.
std::optional<Item> recentItem(const json& e, const std::vector<Item>& statics) {
    if (!e.is_object()) return std::nullopt;
    const std::string key = jsonStr(e, "key");
    if (key.empty()) return std::nullopt;
    for (const auto& it : statics) {
        if (it.key == key) {
            Item copy = it;
            copy.group = Group::Recent;
            return copy;
        }
    }
    const std::string kind = jsonStr(e, "kind");
    if (kind == "track") {
        const auto trk = e.find("track");
        if (trk == e.end() || !trk->is_object()) return std::nullopt;
        auto parsed = trackFromJson(*trk);
        if (parsed.name.empty()) return std::nullopt;
        return trackItem(parsed, Group::Recent);
    }
    if (kind == "album") {
        const std::string id = jsonStr(e, "id");
        const std::wstring title = core::toWide(jsonStr(e, "t"));
        if (id.empty() || title.empty()) return std::nullopt;
        return albumItem(id, title, core::toWide(jsonStr(e, "s")), jsonStr(e, "img"), Group::Recent);
    }
    if (kind == "artist") {
        const std::string id = jsonStr(e, "id");
        const std::wstring title = core::toWide(jsonStr(e, "t"));
        if (id.empty() || title.empty()) return std::nullopt;
        return artistItem(id, title, jsonStr(e, "img"), Group::Recent);
    }
    if (kind == "playlist") {
        const std::string id = jsonStr(e, "id");
        const std::wstring title = core::toWide(jsonStr(e, "t"));
        if (id.empty() || title.empty()) return std::nullopt;
        Item it = playlistItem(id, title, trW("Çalma listesi"), jsonStr(e, "img"), false);
        it.group = Group::Recent;
        return it;
    }
    return std::nullopt;
}

PaletteCatalogResult defaultCatalogSearch(const std::string& query, const YoutubeExplode::CancellationToken& ct) {
    PaletteCatalogResult out;
    try {
        const auto res = ot::ytm::searchQuick(query, 6, ct);
        out.tracks = res.tracks;
        out.albums = res.albums;
        out.artists = res.artists;
    } catch (const YoutubeExplode::Exceptions::OperationCanceledException&) {
    } catch (const std::exception& ex) {
        out.error = ex.what();
    }
    return out;
}

class Palette;
Palette* g_open = nullptr;

class Palette final : public ui::Widget, public ui::OverlayLayer {
public:
    Palette() {
        g_open = this;
        alive_ = std::make_shared<std::atomic<bool>>(true);
        focusable = false;

        box_ = add<ui::TextBox>(ui::TextBox::Look::Search, trW("Komut, sayfa, çalma listesi ya da şarkı ara…"));
        box_->setConfig({.maxLength = 256});
        box_->onChange = [this](const std::wstring&) { queryChanged(); };
        box_->onEscape = [this] { close(); };
        box_->onKey = [this](const ui::KeyEvent& e) { return navKey(e); };

        g_recentCache.reset();
        g_recentCachePath.clear();
        statics_ = staticItems();
        open_.to(1, ui::overlay::duration(ui::motion::medium), ui::Ease::Decelerate);
        refilter();
        rebuildRows();
    }

    ~Palette() override {
        if (alive_) alive_->store(false, std::memory_order_release);
        if (cts_) cts_->cancel();
        if (g_open == this) g_open = nullptr;
        material_.release();
    }

    void type(const std::wstring& text) { box_->setText(text, true); }

    void close() {
        if (closing_) return;
        closing_ = true;
        pending_.clear();
        searching_ = false;
        if (alive_) alive_->store(false, std::memory_order_release);
        if (cts_) cts_->cancel();
        exit_.snap(1);
        exit_.to(0, ui::overlay::duration(140), ui::Ease::Accelerate);
        if (g_open == this) g_open = nullptr;
        if (auto* w = window()) w->removeOverlay(this);
    }

    void layout() override {
        const Rect r = rect();
        const float w = std::min(kPanelW, std::max(280.0f, r.width() - 32.0f));
        const float listMax = std::max(kRowH * 3, std::min(480.0f, r.height() * 0.62f));
        const float listH = std::min(listMax, contentHeight());
        const float top = std::max(40.0f, r.height() * 0.12f);
        const float left = r.cx() - w * 0.5f;
        const float panelH = kPad + kSearchH + 8.0f + listH + kFooterH;
        panel_ = gfx::makeRect(left, top, w, panelH);
        box_->setRect(gfx::makeRect(panel_.left + kPad, panel_.top + kPad, panel_.width() - kPad * 2, kSearchH));
        list_ = gfx::makeRect(panel_.left, panel_.top + kPad + kSearchH + 8.0f, panel_.width(), listH);
        clampScroll();
    }

    void prepareBackdrop(Canvas& c, ui::Window& w) override {
        if (closing_ && !exit_.running()) {
            material_.release();
            return;
        }
        material_.capture(c, w, panel_, ui::overlay::surfaceColor(ui::overlay::Elevation::Dialog));
    }

    bool exiting() const override { return closing_ && exit_.running(); }

    void paint(Canvas& c) override {
        if (!closing_ && !pending_.empty()) {
            const double nowMs = ui::frame::realNow();
            if (nowMs >= pendingAt_) {
                const std::wstring q = pending_;
                pending_.clear();
                search(q);
            } else if (auto* w = window()) {
                w->invalidateAfter(pendingAt_ - nowMs + 1.0);
            }
        }

        const auto& col = colors();
        const float t = std::clamp(open_.value(), 0.0f, 1.0f);
        const float x = closing_ ? std::clamp(exit_.value(), 0.0f, 1.0f) : 1.0f;
        const float alpha = t * x;
        c.fillRect(rect(), col.scrim.mulAlpha(alpha));
        if (alpha <= 0.001f) {
            if (closing_) material_.release();
            return;
        }

        const float dy = (1.0f - ui::ease(ui::Ease::Decelerate, t)) * 8.0f + (1.0f - x) * 6.0f;
        c.pushOpacity(rect(), alpha);
        c.pushTransform(0.0f, dy);
        c.pushScale(0.98f + 0.02f * t, {panel_.cx(), panel_.top});
        ui::paintOverlaySurface(c, panel_, ui::overlay::Elevation::Dialog, &material_);
        paintChildren(c);
        paintList(c);
        paintFooter(c);
        c.popTransform();
        c.popTransform();
        c.popLayer();
    }

    Widget* hitTest(Point p) override {
        if (!visible()) return nullptr;
        if (Widget* w = Widget::hitTest(p); w && w != this) return w;
        return this;   // full-window: clicks on the scrim close
    }

    bool onMouseDown(const ui::MouseEvent& e) override {
        if (!panel_.contains(e.pos)) {
            pressed_ = -1;
            close();
            return true;
        }
        pressed_ = rowAt(e.pos);
        invalidate();
        return true;
    }

    void onMouseUp(const ui::MouseEvent& e) override {
        const int row = rowAt(e.pos);
        if (row >= 0 && row == pressed_) {
            sel_ = row;
            activate(e.shift);
        }
        pressed_ = -1;
    }

    void onMouseMove(const ui::MouseEvent& e) override {
        const int row = rowAt(e.pos);
        if (row >= 0 && row != sel_) {
            sel_ = row;
            invalidate();
        }
    }

    bool onWheel(float dy, float, const ui::MouseEvent& e) override {
        if (list_.contains(e.pos) && dy != 0) {
            clampScroll();
            scroll_.wheel(dy, kRowH * 2, list_.height() * 0.9f);
            invalidate();
        }
        return true;
    }

    bool onKeyDown(const ui::KeyEvent& e) override {
        if (e.vk == VK_ESCAPE) {
            close();
            return true;
        }
        return navKey(e);
    }

    LPCWSTR cursor() const override { return IDC_ARROW; }

    CommandPaletteSnapshot snapshot() const {
        CommandPaletteSnapshot snap;
        snap.open = !closing_;
        snap.closing = closing_;
        snap.searching = searching_;
        snap.panelRect = panel_;
        snap.queryRect = box_ ? box_->rect() : Rect{};
        snap.listRect = list_;
        snap.footerRect = gfx::makeRect(panel_.left, panel_.bottom - kFooterH, panel_.width(), kFooterH);
        snap.query = box_ ? box_->text() : std::wstring{};
        snap.selectedRow = sel_;
        snap.filterFocused = window() && box_ && window()->focusedWidget() == box_;
        for (const auto& r : rows_) {
            snap.rowIsHeader.push_back(r.header);
            snap.rowGroups.push_back(static_cast<int>(r.group));
            if (r.header) {
                snap.rowKeys.push_back({});
                snap.rowTitles.push_back(groupLabel(r.group));
                snap.rowSubtitles.push_back({});
                snap.rowHints.push_back({});
            } else {
                const auto& it = shown_[static_cast<size_t>(r.item)];
                snap.rowKeys.push_back(it.key);
                snap.rowTitles.push_back(it.title);
                snap.rowSubtitles.push_back(it.subtitle);
                snap.rowHints.push_back(it.hint);
            }
        }
        return snap;
    }

private:
    struct Row {
        bool header = false;
        Group group = Group::Commands;
        int item = -1;
        float y = 0, h = 0;
    };

    void queryChanged() {
        refilter();
        const std::wstring q = box_->text();
        ++searchSeq_;
        if (cts_) cts_->cancel();
        searching_ = false;
        catalog_.clear();
        if (q.size() < 2) {
            pending_.clear();
        } else {
            pending_ = q;
            pendingAt_ = ui::frame::realNow() + 300.0;
            if (auto* w = window()) w->invalidateAfter(301.0);
        }
        rebuildRows();
    }

    void search(const std::wstring& q) {
        if (closing_) return;
        if (cts_) cts_->cancel();
        const auto postToUi = host().postToUi;
        if (!postToUi) {
            searching_ = false;
            requestLayout();
            invalidate();
            return;
        }
        cts_ = std::make_shared<YoutubeExplode::CancellationTokenSource>();
        const auto token = cts_->token();
        const uint64_t seq = ++searchSeq_;
        const std::shared_ptr<std::atomic<bool>> alive = alive_;
        const PaletteSearchFn searchFn = host().catalogSearch;
        searching_ = true;
        requestLayout();
        invalidate();
        const std::string queryUtf8 = core::toUtf8(q);

        auto deliver = [this, alive, seq, q](PaletteCatalogResult res) {
            if (!alive || !alive->load(std::memory_order_acquire) || g_open != this || closing_ ||
                seq != searchSeq_ || !box_ || box_->text() != q)
                return;
            searching_ = false;
            catalog_.clear();
            if (!res.error.empty()) {
                core::Log::warn("palette", "catalog search failed: " + res.error);
            } else {
                for (size_t i = 0; i < res.tracks.size() && i < 5; ++i)
                    catalog_.push_back(trackItem(res.tracks[i], Group::Songs));
                for (size_t i = 0; i < res.albums.size() && i < 3; ++i) {
                    const auto& a = res.albums[i];
                    catalog_.push_back(
                        albumItem(a.id, core::toWide(a.name), artistsOf(a.artists), imageOf(a.images), Group::Albums));
                }
                for (size_t i = 0; i < res.artists.size() && i < 3; ++i) {
                    const auto& a = res.artists[i];
                    catalog_.push_back(artistItem(a.id, core::toWide(a.name), imageOf(a.images), Group::Artists));
                }
            }
            rebuildRows();
            requestLayout();
            invalidate();
        };

        try {
            std::thread([queryUtf8, token, alive, searchFn, postToUi, deliver = std::move(deliver)]() mutable {
                PaletteCatalogResult res = searchFn ? searchFn(queryUtf8, token) : defaultCatalogSearch(queryUtf8, token);
                if (token.isCancellationRequested() || !alive || !alive->load(std::memory_order_acquire)) return;
                if (postToUi) {
                    postToUi([alive, deliver = std::move(deliver), res = std::move(res)]() mutable {
                        if (!alive || !alive->load(std::memory_order_acquire)) return;
                        deliver(std::move(res));
                    });
                }
            }).detach();
        } catch (const std::exception& ex) {
            searching_ = false;
            core::Log::warn("palette", std::string("catalog search worker failed: ") + ex.what());
        }
    }

    void refilter() {
        const std::wstring q = shortcuts::fold(box_ ? box_->text() : std::wstring());
        filtered_.clear();
        const bool empty = q.find_first_not_of(L' ') == std::wstring::npos;
        if (empty) {
            for (const auto& e : loadRecent()) {
                if (auto it = recentItem(e, statics_)) filtered_.push_back(std::move(*it));
            }
            for (const auto& it : statics_) {
                if (it.group == Group::Commands) filtered_.push_back(it);
            }
            return;
        }
        // <= 2 chars require stronger word-start / prefix score; >= 3 chars accept substring/subsequence.
        const int minScore = q.size() <= 2 ? 700 : 200;
        for (const auto& it : statics_) {
            int s = shortcuts::fuzzyScore(q, it.foldedTitle);
            const int s2 = shortcuts::fuzzyScore(q, it.foldedAll);
            if (s2 >= 0) s = std::max(s, s2 - 150);
            if (s < minScore) continue;
            Item copy = it;
            copy.score = s;
            filtered_.push_back(std::move(copy));
        }
    }

    void rebuildRows() {
        shown_.clear();
        rows_.clear();
        const std::wstring rawText = box_ ? box_->text() : std::wstring();
        const bool empty = rawText.find_first_not_of(L' ') == std::wstring::npos;
        std::vector<Group> order;
        if (empty) {
            order = {Group::Recent, Group::Commands};
        } else {
            int bestCmd = -1, bestLib = -1;
            for (const auto& it : filtered_) {
                int& best = it.group == Group::Commands ? bestCmd : bestLib;
                best = std::max(best, it.score);
            }
            if (bestLib > bestCmd) order = {Group::Library, Group::Commands};
            else order = {Group::Commands, Group::Library};
            // Catalog groups stay last so arriving async results never move what is under the cursor.
            order.insert(order.end(), {Group::Songs, Group::Artists, Group::Albums});
        }

        float y = 0;
        for (Group g : order) {
            std::vector<const Item*> items;
            for (const auto& it : filtered_) {
                if (it.group == g) items.push_back(&it);
            }
            if (g == Group::Songs || g == Group::Albums || g == Group::Artists) {
                for (const auto& it : catalog_) {
                    if (it.group == g) items.push_back(&it);
                }
            }
            if (!empty && g != Group::Songs && g != Group::Albums && g != Group::Artists) {
                std::stable_sort(items.begin(), items.end(),
                                 [](const Item* a, const Item* b) { return a->score > b->score; });
            }
            const size_t cap =
                empty ? (g == Group::Recent ? kMaxRecent : 60) : (g == Group::Commands || g == Group::Library ? 6 : 5);
            if (items.size() > cap) items.resize(cap);
            if (items.empty()) continue;

            rows_.push_back({true, g, -1, y, kHeaderH});
            y += kHeaderH;
            for (const Item* it : items) {
                shown_.push_back(*it);
                rows_.push_back({false, g, static_cast<int>(shown_.size()) - 1, y, kRowH});
                y += kRowH;
            }
        }
        titles_.clear();
        subs_.clear();
        for (const auto& it : shown_) {
            titles_.emplace_back(it.title, type::body);
            subs_.emplace_back(it.subtitle, type::caption);
        }
        contentH_ = y;
        ++rowsGen_;
        sel_ = -1;
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (!rows_[i].header) {
                sel_ = i;
                break;
            }
        }
        scroll_.snap(0);
        requestLayout();
        invalidate();
    }

    float contentHeight() const {
        const bool status = rows_.empty() || searching_;
        return std::max(kRowH, contentH_ + (status && !rows_.empty() ? kRowH : 0.0f));
    }

    bool navKey(const ui::KeyEvent& e) {
        if (e.ctrl || e.alt) return false;
        switch (e.vk) {
        case VK_DOWN: move(1); return true;
        case VK_UP: move(-1); return true;
        case VK_NEXT: move(6); return true;
        case VK_PRIOR: move(-6); return true;
        case VK_RETURN:
            if (!e.repeat) activate(e.shift);
            return true;
        default: return false;
        }
    }

    void move(int delta) {
        if (rows_.empty()) return;
        const int n = static_cast<int>(rows_.size());
        int i = sel_ < 0 ? -1 : sel_;
        const int step = delta > 0 ? 1 : -1;
        for (int left = std::abs(delta); left > 0;) {
            int next = i + step;
            while (next >= 0 && next < n && rows_[next].header) next += step;
            if (next < 0 || next >= n) {
                if (std::abs(delta) == 1) {
                    next = step > 0 ? 0 : n - 1;
                    while (next >= 0 && next < n && rows_[next].header) next += step;
                    if (next < 0 || next >= n) return;
                } else {
                    break;
                }
            }
            i = next;
            --left;
        }
        if (i < 0) return;
        sel_ = i;
        const Row& r = rows_[sel_];
        const float top = sel_ > 0 && rows_[sel_ - 1].header ? rows_[sel_ - 1].y : r.y;
        float y = scroll_.target();
        if (top < y) y = top;
        if (r.y + r.h > y + list_.height()) y = r.y + r.h - list_.height();
        clampScroll();
        if (y != scroll_.target()) scroll_.glideTo(y);
        invalidate();
    }

    void activate(bool alt) {
        if (sel_ < 0 || sel_ >= static_cast<int>(rows_.size()) || rows_[sel_].header) return;
        const Item it = shown_[static_cast<size_t>(rows_[sel_].item)];
        remember(it);
        close();   // close first so commands opening dialogs or changing routes see a clean host
        if (it.run) it.run(alt);
    }

    int rowAt(Point p) const {
        if (!list_.contains(p)) return -1;
        const float y = p.y - list_.top + scroll_.value();
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (!rows_[i].header && y >= rows_[i].y && y < rows_[i].y + rows_[i].h) return i;
        }
        return -1;
    }

    void clampScroll() { scroll_.setBounds(0.0f, std::max(0.0f, contentH_ - list_.height())); }

    void paintList(Canvas& c) {
        const auto& col = colors();
        c.pushClip(list_);
        const float off = scroll_.value();
        if (sel_ >= 0 && sel_ < static_cast<int>(rows_.size())) {
            const float y = rows_[sel_].y;
            if (sel_ != glideSel_ || glideGen_ != rowsGen_) {
                if (glideSel_ >= 0 && glideGen_ == rowsGen_)
                    selY_.to(y, ui::overlay::duration(ui::motion::fast), ui::Ease::Standard);
                else selY_.snap(y);
                glideSel_ = sel_;
                glideGen_ = rowsGen_;
            }
            const Rect bg = gfx::makeRect(list_.left, list_.top + selY_.value() - off, list_.width(), kRowH).inset(6, 2);
            c.fillRounded(bg, ui::overlay::radius(), col.overlaySelected);
            c.fillRect(gfx::makeRect(bg.left, bg.top + 8, 2, bg.height() - 16), accent().base);
        }

        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            const Row& row = rows_[i];
            const Rect r = gfx::makeRect(list_.left, list_.top + row.y - off, list_.width(), row.h);
            if (r.bottom < list_.top || r.top > list_.bottom) continue;
            if (row.header) {
                c.text(groupLabel(row.group), type::monoLabel,
                       gfx::makeRect(r.left + 20, r.top + 10, r.width() - 40, r.height() - 10),
                       col.fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Left);
                continue;
            }
            const Item& it = shown_[static_cast<size_t>(row.item)];
            const bool selected = i == sel_;
            const bool pressed = i == pressed_;
            if (pressed && !selected) {
                c.fillRounded(r.inset(6, 2), ui::overlay::radius(), col.overlayPressed);
            }
            const Rect art = gfx::makeRect(r.left + 16, r.cy() - 16, 32, 32);
            const auto cover = it.imageUrl.empty()
                                   ? std::shared_ptr<const gfx::DecodedCover>{}
                                   : gfx::CoverImageCache::get().request(core::toWide(it.imageUrl),
                                                                         static_cast<int>(32 * c.scale()));
            bool drewCover = false;
            if (cover && !cover->pbgra.empty() && cover->width > 0 && cover->height > 0) {
                const float imgRadius = it.round ? 16.0f : radii().art;
                drewCover = c.renderer().drawCoverPixels(cover->cacheKey, cover->pbgra.data(), cover->width,
                                                         cover->height, cover->stride, art, 1.0f, imgRadius);
            }
            if (!drewCover) {
                if (it.round) c.fillCircle({art.cx(), art.cy()}, 16.0f, col.bgOverlay);
                else c.fillRounded(art, radii().art, col.bgOverlay);
                c.icon(it.icon.empty() ? "music-note" : it.icon, art.center(18, 18),
                       selected ? accent().base : col.fgSecondary);
            }

            const float x = art.right + 12.0f;
            float right = r.right - 20.0f;
            if (!it.hint.empty()) {
                const float hw = 132.0f;
                c.text(it.hint, type::monoMeta, gfx::makeRect(right - hw, r.top, hw, r.height()),
                       col.fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Right);
                right -= hw + 12.0f;
            }
            c.text(titles_[static_cast<size_t>(row.item)], gfx::makeRect(x, r.top + 7, right - x, 18),
                   col.fgPrimary, gfx::VAlign::Center);
            c.text(subs_[static_cast<size_t>(row.item)], gfx::makeRect(x, r.top + 26, right - x, 16),
                   col.fgSecondary, gfx::VAlign::Center);
        }

        const float statusY = list_.top + contentH_ - off;
        if (searching_ || rows_.empty()) {
            const std::wstring msg = searching_ ? trW("Katalogda aranıyor…") : trW("Sonuç bulunamadı");
            c.text(msg, type::secondary, gfx::makeRect(list_.left + 20, statusY, list_.width() - 40, kRowH),
                   col.fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Left);
        }
        c.popClip();
    }

    void paintFooter(Canvas& c) {
        const auto& col = colors();
        const Rect f = gfx::makeRect(panel_.left, panel_.bottom - kFooterH, panel_.width(), kFooterH);
        c.hline(f.left, f.right, f.top, col.hairSubtle);
        c.text(trW("↑↓ seç · Enter aç · Shift+Enter çal ya da sıraya ekle · Esc kapat"), type::monoMeta,
               f.inset(20, 0), col.fgTertiary, gfx::VAlign::Center, gfx::TextAlign::Left);
    }

    ui::TextBox* box_ = nullptr;
    std::vector<Item> statics_, filtered_, catalog_, shown_;
    std::vector<Row> rows_;
    std::vector<gfx::Text> titles_, subs_;
    float contentH_ = 0;
    ui::SmoothScroll scroll_;
    int sel_ = -1, pressed_ = -1;
    Rect panel_{}, list_{};
    ui::Anim open_, exit_, selY_;
    int glideSel_ = -1, rowsGen_ = 0, glideGen_ = -1;
    ui::Acrylic material_;
    bool closing_ = false, searching_ = false;
    std::wstring pending_;
    double pendingAt_ = 0;
    uint64_t searchSeq_ = 0;
    std::shared_ptr<std::atomic<bool>> alive_;
    std::shared_ptr<YoutubeExplode::CancellationTokenSource> cts_;
};

} // namespace

void configureCommandPalette(CommandPaletteHost h) { host() = std::move(h); }

void openCommandPalette(const std::wstring& query) {
    auto* w = host().window;
    if (!w || g_open) return;
    auto* p = static_cast<Palette*>(w->pushOverlay(std::make_unique<Palette>(), true));
    if (!query.empty()) p->type(query);
    w->invalidateFrom(nullptr, nullptr);
}

void toggleCommandPalette() {
    if (g_open) g_open->close();
    else openCommandPalette();
}

bool commandPaletteOpen() { return g_open != nullptr; }

void shutdownCommandPalette() {
    if (g_open) g_open->close();
    host() = {};
}

CommandPaletteSnapshot commandPaletteSnapshotForTests() {
    if (!g_open) return {};
    return g_open->snapshot();
}

} // namespace ot::app
