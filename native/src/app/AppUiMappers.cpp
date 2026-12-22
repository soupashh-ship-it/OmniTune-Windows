#include "app/AppUiMappers.h"
#include "app/Batch3Fixture.h"
#include "audio/SmartOrder.h"
#include "core/I18n.h"
#include "core/Util.h"
#include "gfx/CoverImageCache.h"
#include "gfx/Window.h"
#include "lyrics/LyricsLrc.h"
#include "ui/Popups.h"
#include "ui/QueuePanelLayout.h"
#include "ui/ShellInternal.h"
#include "ui/SidebarLayout.h"
#include "ui/Window.h"

#include <windows.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ot::app {

namespace fs = std::filesystem;

bool openSidebarPlaylistContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point) {
    const ot::ui::SidebarLayout sidebar(static_cast<float>(state.windowWidth), state.sidebarWidth, state.sidebarCollapsed);
    if (sidebar.compact || sidebar.collapsed || state.localPlaylists.empty()) return false;
    std::vector<ot::ui::detail::ControlSlotDesc> controls;
    ot::ui::detail::collectSidebarControls(state, controls);
    constexpr std::string_view prefix = "sidebar-playlist-";
    for (const auto& control : controls) {
        if (!control.focusKey.starts_with(prefix)) continue;
        ot::gfx::Rect bounds = control.rect;
        if (control.inSidebarScroll) {
            bounds.top -= state.sidebarScrollOffset;
            bounds.bottom -= state.sidebarScrollOffset;
        }
        if (!bounds.contains(point)) continue;
        const std::string id = control.focusKey.substr(prefix.size());
        const auto selectPlaylist = [&state, id] {
            const auto found = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
                                            [&](const auto& playlist) { return playlist.id == id; });
            if (found == state.localPlaylists.end()) return;
            state.selectedPlaylistId = id;
            state.selectedPlaylistIndex = static_cast<int>(found - state.localPlaylists.begin());
            state.playlistNameInput = found->name;
            state.playlistDescriptionInput = found->description;
            state.selectedPlaylistTrack = 0;
            state.playlistStatus.clear();
            state.route = ot::ui::Route::Playlists;
        };
        std::vector<ot::ui::MenuItem> items;
        items.push_back({L"Open playlist", "playlist", L"", selectPlaylist});
        items.push_back({L"Rename playlist", "edit", L"", selectPlaylist});
        items.push_back(ot::ui::MenuItem::sep());
        ot::ui::MenuItem remove{L"Delete playlist…", "trash", L"", [&state, &host, id, selectPlaylist] {
            selectPlaylist();
            ot::ui::Dialog::confirm(&host, L"Delete playlist", L"Delete this playlist? This cannot be undone.",
                                    L"Delete", [&state, id] {
                                        state.selectedPlaylistId = id;
                                        state.requestDeletePlaylist = true;
                                    }, true);
        }};
        remove.destructive = true;
        items.push_back(std::move(remove));
        ot::ui::Menu::open(&host, point, std::move(items));
        return true;
    }
    return false;
}

bool openQueueRowContextMenu(ot::ui::ShellState& state, ot::ui::Window& host, ot::gfx::Point point) {
    if (!state.queueDrawerOpen || state.queueHistoryView || state.queueRows.empty()) return false;
    const ot::ui::QueuePanelLayout layout(static_cast<float>(state.windowWidth), static_cast<float>(state.windowHeight),
                                          state.route == ot::ui::Route::NowPlaying);
    if (!layout.viewport.contains(point)) return false;
    const int first = ot::ui::detail::queueFirstUpcoming(state);
    const float offset = state.scrolls[ot::ui::detail::scrollIndexFor(ot::ui::ScrollSurface::Queue)].offset;
    const int index = first + static_cast<int>(std::floor((point.y - layout.viewport.top + offset) /
                                                          ot::ui::QueuePanelLayout::rowHeight));
    if (index < first || index >= static_cast<int>(state.queueRows.size())) return false;
    std::vector<ot::ui::MenuItem> items;
    items.push_back({L"Play now", "play", L"", [&state, index] { state.requestPlayQueueIndex = index; }});
    items.push_back({L"Play next", "queue", L"", [&state, index, first] {
        if (index != first) {
            state.requestMoveQueueFrom = index;
            state.requestMoveQueueTo = first;
        }
    }});
    items.push_back(ot::ui::MenuItem::sep());
    ot::ui::MenuItem remove{L"Remove from queue", "remove", L"", [&state, index] {
        state.requestRemoveQueueIndex = index;
    }};
    remove.destructive = true;
    items.push_back(std::move(remove));
    ot::ui::Menu::open(&host, point, std::move(items));
    return true;
}

bool systemUsesLightTheme() {
    HKEY key = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                        KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD value = 0;
    DWORD size = sizeof value;
    const bool light = ::RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                                          reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
                       value != 0;
    ::RegCloseKey(key);
    return light;
}

void pumpFor(int milliseconds, ot::gfx::Window* win) {
    const ULONGLONG end = ::GetTickCount64() + static_cast<ULONGLONG>(milliseconds);
    MSG message{};
    while (::GetTickCount64() < end) {
        while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
        if (win && win->needsFrame()) {
            if (HANDLE h = win->frameWaitable()) ::WaitForSingleObjectEx(h, 20, TRUE);
            win->render();
        } else {
            ::Sleep(10);
        }
    }
}

std::wstring queueStatusName(ot::audio::downloads::DownloadQueueStatus status) {
    using ot::audio::downloads::DownloadQueueStatus;
    switch (status) {
        case DownloadQueueStatus::Running: return L"Running";
        case DownloadQueueStatus::Paused: return L"Paused";
        case DownloadQueueStatus::Completed: return L"Completed";
        case DownloadQueueStatus::Failed: return L"Failed";
        case DownloadQueueStatus::Cancelled: return L"Cancelled";
        default: return L"Queued";
    }
}

bool refreshDownloadRows(ot::ui::ShellState& state, ot::audio::downloads::DownloadQueue& queue) {
    if (!ot::app::qa::fixtureRoot().empty()) return false;
    using ot::audio::downloads::DownloadQueueStatus;
    std::vector<ot::ui::DownloadRowState> rows;
    bool hasActive = false;
    bool hasPaused = false;
    for (const auto& item : queue.snapshot()) {
        ot::ui::DownloadRowState row;
        row.id = item.id;
        row.title = ot::core::toWide(item.title);
        row.status = queueStatusName(item.status);
        row.progress = static_cast<float>(std::round(std::clamp(item.progress, 0.0, 1.0) * 100.0) / 100.0);
        row.paused = item.status == DownloadQueueStatus::Paused;
        row.canCancel = item.status == DownloadQueueStatus::Queued ||
                        item.status == DownloadQueueStatus::Running ||
                        item.status == DownloadQueueStatus::Paused;
        row.canPause = item.status == DownloadQueueStatus::Queued ||
                       item.status == DownloadQueueStatus::Running;
        row.canRetry = item.status == DownloadQueueStatus::Failed;
        if (item.status == DownloadQueueStatus::Queued || item.status == DownloadQueueStatus::Running) hasActive = true;
        if (row.paused) hasPaused = true;
        row.artist = ot::core::toWide(item.artist);
        row.durationMs = item.result.transcode.outputDurationMs > 0 ? item.result.transcode.outputDurationMs
                                                                    : item.durationMs;
        if (item.status == DownloadQueueStatus::Completed) {
            row.canPlay = !item.result.outputPath.empty();
            row.filePath = item.result.outputPath.wstring();
            row.detail = item.result.skippedExisting ? L"Already in your downloads folder"
                                                     : L"Saved: " + item.result.outputPath.filename().wstring();
        } else if (item.status == DownloadQueueStatus::Paused) {
            row.detail = L"Paused";
        } else if (item.status == DownloadQueueStatus::Failed) {
            row.detail = ot::core::toWide(item.result.error);
        } else if (item.status == DownloadQueueStatus::Cancelled) {
            row.detail = L"Cancelled";
        }
        rows.push_back(std::move(row));
    }
    const bool nextAllPaused = hasPaused && !hasActive;
    const bool allPausedChanged = (state.downloadsAllPaused != nextAllPaused);
    state.downloadsAllPaused = nextAllPaused;
    if (rows == state.downloads) return allPausedChanged;
    for (const auto& row : rows) {
        const auto previous = std::find_if(state.downloads.begin(), state.downloads.end(),
                                           [&](const auto& item) { return item.id == row.id; });
        if (previous == state.downloads.end() || previous->status == row.status) continue;
        if (row.status == L"Completed")
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, L"Download complete: " + row.title,
                              ot::core::nowUnixMs());
        else if (row.status == L"Failed")
            ot::ui::pushToast(state, ot::ui::ToastKind::Error, L"Download failed: " + row.title,
                              ot::core::nowUnixMs());
    }
    state.downloads = std::move(rows);
    return true;
}

std::wstring formatDurationMs(int64_t durationMs) {
    if (durationMs <= 0) return {};
    const int64_t totalSeconds = durationMs / 1000;
    const int64_t minutes = totalSeconds / 60;
    const int64_t seconds = totalSeconds % 60;
    return std::to_wstring(minutes) + (seconds < 10 ? L":0" : L":") + std::to_wstring(seconds);
}

std::string radioJsonString(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

int radioJsonInteger(const nlohmann::json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end()) return 0;
    try {
        if (found->is_number_integer()) return found->get<int>();
        if (found->is_string()) return std::stoi(found->get<std::string>());
    } catch (...) {
    }
    return 0;
}

nlohmann::json radioStationDocument(const ot::ui::RadioStationUiState& station) {
    return {
        {"id", station.id}, {"streamUrl", station.streamUrl}, {"homepage", station.homepage},
        {"favicon", station.favicon}, {"countryCode", station.countryCode}, {"codec", station.codec},
        {"name", ot::core::toUtf8(station.name)}, {"country", ot::core::toUtf8(station.country)},
        {"tags", ot::core::toUtf8(station.tags)}, {"bitrate", station.bitrate}, {"votes", station.votes},
        {"isHls", station.isHls}
    };
}

std::optional<ot::ui::RadioStationUiState> radioStationFromDocument(const nlohmann::json& document) {
    if (!document.is_object()) return std::nullopt;
    ot::ui::RadioStationUiState station;
    station.id = radioJsonString(document, "id");
    station.streamUrl = radioJsonString(document, "streamUrl");
    if (station.id.empty() || station.streamUrl.empty()) return std::nullopt;
    station.homepage = radioJsonString(document, "homepage");
    station.favicon = radioJsonString(document, "favicon");
    station.countryCode = radioJsonString(document, "countryCode");
    station.codec = radioJsonString(document, "codec");
    station.name = ot::core::toWide(radioJsonString(document, "name"));
    station.country = ot::core::toWide(radioJsonString(document, "country"));
    station.tags = ot::core::toWide(radioJsonString(document, "tags"));
    station.bitrate = radioJsonInteger(document, "bitrate");
    station.votes = radioJsonInteger(document, "votes");
    const auto hls = document.find("isHls");
    station.isHls = hls != document.end() && hls->is_boolean() && hls->get<bool>();
    return station;
}

void loadRadioState(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    try {
        const auto document = nlohmann::json::parse(*content);
        if (!document.is_object()) return;
        const auto loadList = [&](const char* key, std::vector<ot::ui::RadioStationUiState>& target) {
            const auto found = document.find(key);
            if (found == document.end() || !found->is_array()) return;
            for (const auto& item : *found) {
                if (const auto station = radioStationFromDocument(item)) target.push_back(*station);
                if (target.size() >= 200) break;
            }
        };
        loadList("favorites", state.radioFavorites);
        loadList("recent", state.radioRecent);
        state.radioCountryCode = radioJsonString(document, "selectedCountry");
        state.radioActiveTag = ot::core::toWide(radioJsonString(document, "selectedTag"));
    } catch (...) {
        // An unreadable optional radio cache should not prevent app startup.
    }
}

bool saveRadioState(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = nlohmann::json::object();
    document["favorites"] = nlohmann::json::array();
    document["recent"] = nlohmann::json::array();
    for (const auto& station : state.radioFavorites) document["favorites"].push_back(radioStationDocument(station));
    for (const auto& station : state.radioRecent) document["recent"].push_back(radioStationDocument(station));
    document["selectedCountry"] = state.radioCountryCode;
    document["selectedTag"] = ot::core::toUtf8(state.radioActiveTag);
    return ot::core::writeFileUtf8(path, document.dump(2));
}

std::string recentSearchJsonString(const nlohmann::json& object, const char* pascalKey, const char* camelKey) {
    for (const char* key : {pascalKey, camelKey}) {
        const auto found = object.find(key);
        if (found != object.end() && found->is_string()) return found->get<std::string>();
    }
    return {};
}

int64_t recentSearchJsonInteger(const nlohmann::json& object) {
    for (const char* key : {"TimestampUnix", "timestampUnix"}) {
        const auto found = object.find(key);
        if (found == object.end()) continue;
        try {
            if (found->is_number_integer()) return found->get<int64_t>();
        } catch (...) {
        }
    }
    return 0;
}

void loadRecentSearches(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    const auto document = nlohmann::json::parse(*content, nullptr, false);
    if (document.is_discarded() || !document.is_array()) return;
    for (const auto& item : document) {
        if (!item.is_object()) continue;
        ot::ui::SearchRecentUiState recent;
        recent.kind = recentSearchJsonString(item, "Kind", "kind");
        if (recent.kind.empty()) recent.kind = "query";
        recent.id = recentSearchJsonString(item, "Id", "id");
        recent.title = ot::core::toWide(recentSearchJsonString(item, "Title", "title"));
        recent.subtitle = ot::core::toWide(recentSearchJsonString(item, "Subtitle", "subtitle"));
        recent.timestampUnix = recentSearchJsonInteger(item);
        if (recent.title.empty()) continue;
        state.recentSearches.push_back(std::move(recent));
        if (state.recentSearches.size() >= 24) break;
    }
}

bool saveRecentSearches(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = nlohmann::json::array();
    for (const auto& recent : state.recentSearches) {
        document.push_back({{"Kind", recent.kind}, {"Id", recent.id},
                            {"Title", ot::core::toUtf8(recent.title)},
                            {"Subtitle", ot::core::toUtf8(recent.subtitle)},
                            {"Images", nlohmann::json::array()}, {"TimestampUnix", recent.timestampUnix}});
    }
    return ot::core::writeFileUtf8(path, document.dump(2));
}

const nlohmann::json* stationMixProperty(const nlohmann::json& object, const char* camelKey,
                                         const char* pascalKey) {
    if (!object.is_object()) return nullptr;
    auto found = object.find(camelKey);
    if (found == object.end()) found = object.find(pascalKey);
    return found == object.end() ? nullptr : &*found;
}

std::string stationMixString(const nlohmann::json& object, const char* camelKey, const char* pascalKey) {
    const auto* value = stationMixProperty(object, camelKey, pascalKey);
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}

int stationMixInteger(const nlohmann::json& object, const char* camelKey, const char* pascalKey) {
    const auto* value = stationMixProperty(object, camelKey, pascalKey);
    if (!value) return 0;
    try {
        if (value->is_number_integer()) return value->get<int>();
        if (value->is_string()) return std::stoi(value->get<std::string>());
    } catch (...) {
    }
    return 0;
}

int stationMixSeedKind(const nlohmann::json& seed) {
    const auto* kind = stationMixProperty(seed, "kind", "Kind");
    if (!kind) return 0;
    if (kind->is_number_integer()) return std::clamp(kind->get<int>(), 0, 3);
    if (!kind->is_string()) return 0;
    std::string name = kind->get<std::string>();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (name == "track") return 1;
    if (name == "tag") return 2;
    if (name == "mood") return 3;
    return 0;
}

std::optional<ot::ui::SavedStationMixUiState> stationMixFromDocument(const nlohmann::json& document) {
    if (!document.is_object()) return std::nullopt;
    ot::ui::SavedStationMixUiState station;
    station.id = stationMixString(document, "id", "Id");
    station.name = ot::core::toWide(stationMixString(document, "name", "Name"));
    if (station.id.empty() || station.name.empty()) return std::nullopt;
    if (const auto* discovery = stationMixProperty(document, "discovery", "Discovery")) {
        try {
            if (discovery->is_number()) {
                const double value = discovery->get<double>();
                station.discovery = std::clamp(static_cast<int>(std::lround(value <= 1.0 ? value * 100.0 : value)), 0, 100);
            }
        } catch (...) {
        }
    }
    station.eraFrom = stationMixInteger(document, "eraFrom", "EraFrom");
    station.eraTo = stationMixInteger(document, "eraTo", "EraTo");
    station.createdUnix = stationMixInteger(document, "createdUnix", "CreatedUnix");
    station.updatedUnix = stationMixInteger(document, "updatedUnix", "UpdatedUnix");
    if (const auto* seeds = stationMixProperty(document, "seeds", "Seeds"); seeds && seeds->is_array()) {
        for (const auto& seedDoc : *seeds) {
            if (!seedDoc.is_object()) continue;
            ot::ui::StationMixSeedUiState seed;
            seed.kind = stationMixSeedKind(seedDoc);
            seed.id = stationMixString(seedDoc, "id", "Id");
            seed.mbid = stationMixString(seedDoc, "mbid", "Mbid");
            seed.name = ot::core::toWide(stationMixString(seedDoc, "name", "Name"));
            seed.artistName = ot::core::toWide(stationMixString(seedDoc, "artistName", "ArtistName"));
            seed.imageUrl = ot::core::toWide(stationMixString(seedDoc, "imageUrl", "ImageUrl"));
            if (!seed.name.empty()) station.seeds.push_back(std::move(seed));
            if (station.seeds.size() >= 5) break;
        }
    }
    if (const auto* covers = stationMixProperty(document, "covers", "Covers"); covers && covers->is_array()) {
        for (const auto& cover : *covers) {
            if (!cover.is_string()) continue;
            const std::string url = cover.get<std::string>();
            if (!url.empty()) station.covers.push_back(ot::core::toWide(url));
            if (station.covers.size() >= 4) break;
        }
    }
    return station;
}

void loadStationMixes(const fs::path& path, ot::ui::ShellState& state) {
    const auto content = ot::core::readFileUtf8(path);
    if (!content) return;
    const auto document = nlohmann::json::parse(*content, nullptr, false);
    if (document.is_discarded()) return;
    const nlohmann::json* stations = &document;
    if (document.is_object()) {
        stations = stationMixProperty(document, "stations", "Stations");
    }
    if (!stations || !stations->is_array()) return;
    for (const auto& item : *stations) {
        if (const auto station = stationMixFromDocument(item))
            state.savedStationMixes.push_back(*station);
        if (state.savedStationMixes.size() >= 50) break;
    }
}

bool saveStationMixes(const fs::path& path, const ot::ui::ShellState& state) {
    nlohmann::json document = {{"v", 1}, {"stations", nlohmann::json::array()}};
    for (const auto& station : state.savedStationMixes) {
        nlohmann::json seeds = nlohmann::json::array();
        for (const auto& seed : station.seeds) {
            seeds.push_back({{"kind", seed.kind}, {"id", seed.id}, {"mbid", seed.mbid},
                             {"name", ot::core::toUtf8(seed.name)},
                             {"artistName", ot::core::toUtf8(seed.artistName)},
                             {"imageUrl", ot::core::toUtf8(seed.imageUrl)}});
        }
        nlohmann::json covers = nlohmann::json::array();
        for (const auto& cover : station.covers) covers.push_back(ot::core::toUtf8(cover));
        document["stations"].push_back({
            {"id", station.id}, {"name", ot::core::toUtf8(station.name)}, {"seeds", std::move(seeds)},
            {"discovery", static_cast<double>(station.discovery) / 100.0}, {"eraFrom", station.eraFrom},
            {"eraTo", station.eraTo}, {"createdUnix", station.createdUnix},
            {"updatedUnix", station.updatedUnix}, {"covers", std::move(covers)}});
    }
    return ot::core::writeFileUtf8(path, document.dump(2));
}

std::vector<ot::ui::StationMixSeedUiState> currentStationMixSeeds(const ot::ui::ShellState& state) {
    if (!state.stationMixDraftSeedsDirty && !state.stationMixDraft.seeds.empty())
        return state.stationMixDraft.seeds;
    static constexpr std::array<std::string_view, 9> moods{
        "chill", "happy", "energetic", "melancholic", "romantic", "dark", "uplifting", "dreamy", "party"
    };
    const auto sameName = [](const std::wstring& left, const std::wstring& right) {
        return ot::core::foldForSearch(ot::core::toUtf8(left)) == ot::core::foldForSearch(ot::core::toUtf8(right));
    };
    const auto sameSeed = [&](const ot::ui::StationMixSeedUiState& left,
                              const ot::ui::StationMixSeedUiState& right) {
        if (left.kind != right.kind) return false;
        if (!left.id.empty() && !right.id.empty()) return left.id == right.id;
        if (left.kind == 1 && !left.artistName.empty() && !right.artistName.empty())
            return sameName(left.name, right.name) && sameName(left.artistName, right.artistName);
        return sameName(left.name, right.name);
    };
    std::vector<std::pair<int, std::wstring>> tagTokens;
    const std::string tagsInput = ot::core::toUtf8(state.stationMixTags);
    std::size_t begin = 0;
    while (begin <= tagsInput.size()) {
        const std::size_t end = tagsInput.find(',', begin);
        std::string tag = tagsInput.substr(begin, end == std::string::npos ? end : end - begin);
        const auto first = tag.find_first_not_of(" \t\r\n");
        const auto last = tag.find_last_not_of(" \t\r\n");
        if (first != std::string::npos) {
            tag = tag.substr(first, last - first + 1);
            std::string folded = tag;
            std::transform(folded.begin(), folded.end(), folded.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            const int kind = std::find(moods.begin(), moods.end(), folded) != moods.end() ? 3 : 2;
            tagTokens.emplace_back(kind, ot::core::toWide(tag));
        }
        if (end == std::string::npos) break;
        begin = end + 1;
    }

    std::vector<ot::ui::StationMixSeedUiState> seeds;
    const auto addSeed = [&](ot::ui::StationMixSeedUiState candidate) {
        if (candidate.name.empty() || seeds.size() >= 5) return;
        if (std::any_of(seeds.begin(), seeds.end(), [&](const auto& selected) {
                return sameSeed(selected, candidate);
            })) return;
        const auto original = std::find_if(state.stationMixDraft.seeds.begin(), state.stationMixDraft.seeds.end(),
            [&](const auto& original) { return sameSeed(original, candidate); });
        if (original != state.stationMixDraft.seeds.end()) {
            seeds.push_back(*original);
        } else {
            seeds.push_back(std::move(candidate));
        }
    };

    for (const auto& seed : state.stationMixDraft.seeds) {
        const bool selectedTag = seed.kind == 2 && std::any_of(tagTokens.begin(), tagTokens.end(), [&](const auto& token) {
            return token.first == 2 && sameName(token.second, seed.name);
        });
        if (seed.kind == 0 || seed.kind == 1 || seed.kind == 3 || selectedTag) addSeed(seed);
    }
    for (auto& [kind, name] : tagTokens) {
        ot::ui::StationMixSeedUiState seed;
        seed.kind = kind;
        seed.name = std::move(name);
        addSeed(std::move(seed));
    }
    return seeds;
}

int stationMixYearValue(const std::wstring& text) {
    try {
        std::size_t consumed = 0;
        const int year = std::stoi(text, &consumed);
        if (consumed != text.size()) return 0;
        return std::clamp(year, 1900, 2100);
    } catch (...) {
        return 0;
    }
}

void recordRecentSearch(const fs::path& path, ot::ui::ShellState& state, std::wstring title) {
    if (title.empty()) return;
    const auto sameQuery = [&](const ot::ui::SearchRecentUiState& recent) {
        if (recent.kind != "query" || recent.title.size() != title.size()) return false;
        for (std::size_t i = 0; i < title.size(); ++i)
            if (std::towlower(recent.title[i]) != std::towlower(title[i])) return false;
        return true;
    };
    std::erase_if(state.recentSearches, sameQuery);
    ot::ui::SearchRecentUiState recent;
    recent.kind = "query";
    recent.title = std::move(title);
    recent.timestampUnix = ot::core::nowUnixMs() / 1000;
    state.recentSearches.insert(state.recentSearches.begin(), std::move(recent));
    if (state.recentSearches.size() > 24) state.recentSearches.resize(24);
    saveRecentSearches(path, state);
}

std::wstring firstCatalogImageUrl(const std::vector<ot::catalog::Image>& images) {
    return images.empty() ? std::wstring{} : ot::core::toWide(images.front().url);
}

std::string catalogArtistsText(const std::vector<ot::catalog::ArtistRef>& artists) {
    std::string out;
    for (const auto& a : artists) {
        if (a.name.empty()) continue;
        if (!out.empty()) out += ", ";
        out += a.name;
    }
    return out;
}

std::vector<ot::ui::SearchResultRowState> mapCatalogSearchResults(
    const ot::catalog::SearchResults& results, ot::ui::SearchFilterMode mode,
    const ot::core::ContentFilterStore* contentFilter) {
    std::vector<ot::ui::SearchResultRowState> rows;
    auto isAi = [&](const std::string& artistId, const std::string& artistName) {
        return contentFilter && contentFilter->isCertainAi({artistId, artistName});
    };
    if (mode == ot::ui::SearchFilterMode::SpotifyUsers) {
        rows.reserve(results.profiles.size());
        for (const auto& profile : results.profiles) {
            if (profile.id.empty()) continue;
            ot::ui::SearchResultRowState row;
            row.kind = "user";
            row.browseId = profile.id;
            row.title = ot::core::toWide(profile.name.empty() ? profile.username : profile.name);
            row.artist = ot::core::toWide(profile.username.empty() ? "Spotify profile" : "@" + profile.username);
            row.coverSource = firstCatalogImageUrl(profile.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeAll) {
        rows.reserve(results.tracks.size() + results.videos.size() + results.artists.size() + results.albums.size() +
                     results.playlists.size() + results.profiles.size());
        for (const auto& track : results.tracks) {
            ot::ui::SearchResultRowState row;
            row.videoId = track.videoId;
            row.kind = "song";
            row.browseId = track.id;
            row.title = ot::core::toWide(track.name);
            const std::string artistName = catalogArtistsText(track.artists);
            const std::string artistId = track.artists.empty() ? std::string{} : track.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(track.album.name);
            row.durationMs = track.durationMs;
            row.duration = formatDurationMs(track.durationMs);
            row.coverSource = firstCatalogImageUrl(track.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& video : results.videos) {
            ot::ui::SearchResultRowState row;
            row.videoId = video.videoId;
            row.kind = "video";
            row.browseId = video.id;
            row.title = ot::core::toWide(video.name);
            const std::string artistName = catalogArtistsText(video.artists);
            const std::string artistId = video.artists.empty() ? std::string{} : video.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(video.album.name);
            row.durationMs = video.durationMs;
            row.duration = formatDurationMs(video.durationMs);
            row.coverSource = firstCatalogImageUrl(video.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& artist : results.artists) {
            ot::ui::SearchResultRowState row;
            row.kind = "artist";
            row.artistId = artist.id;
            row.browseId = artist.id;
            row.title = ot::core::toWide(artist.name);
            row.artist = L"Artist";
            row.coverSource = firstCatalogImageUrl(artist.images);
            row.isAiMarked = isAi(artist.id, artist.name);
            rows.push_back(std::move(row));
        }
        for (const auto& album : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "album";
            row.browseId = album.id;
            row.title = ot::core::toWide(album.name);
            const std::string artistName = catalogArtistsText(album.artists);
            const std::string artistId = album.artists.empty() ? std::string{} : album.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(album.year());
            row.coverSource = firstCatalogImageUrl(album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        for (const auto& playlist : results.playlists) {
            ot::ui::SearchResultRowState row;
            row.kind = "playlist";
            row.browseId = playlist.id;
            row.title = ot::core::toWide(playlist.name);
            row.artist = ot::core::toWide(playlist.ownerName.empty() ? "Playlist" : playlist.ownerName);
            row.coverSource = firstCatalogImageUrl(playlist.images);
            rows.push_back(std::move(row));
        }
        for (const auto& profile : results.profiles) {
            if (profile.id.empty()) continue;
            ot::ui::SearchResultRowState row;
            row.kind = "user";
            row.browseId = profile.id;
            row.title = ot::core::toWide(profile.name.empty() ? profile.username : profile.name);
            row.artist = ot::core::toWide(profile.username.empty() ? "Spotify profile" : "@" + profile.username);
            row.coverSource = firstCatalogImageUrl(profile.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeVideos) {
        rows.reserve(results.videos.size());
        for (const auto& video : results.videos) {
            ot::ui::SearchResultRowState row;
            row.videoId = video.videoId;
            row.kind = "video";
            row.browseId = video.id;
            row.title = ot::core::toWide(video.name);
            const std::string artistName = catalogArtistsText(video.artists);
            const std::string artistId = video.artists.empty() ? std::string{} : video.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(video.album.name);
            row.durationMs = video.durationMs;
            row.duration = formatDurationMs(video.durationMs);
            row.coverSource = firstCatalogImageUrl(video.album.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeAlbums) {
        rows.reserve(results.albums.size());
        for (const auto& a : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "album";
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            const std::string artistName = catalogArtistsText(a.artists);
            const std::string artistId = a.artists.empty() ? std::string{} : a.artists.front().id;
            row.artistId = artistId;
            row.artist = ot::core::toWide(artistName);
            row.album = ot::core::toWide(a.year());
            row.coverSource = firstCatalogImageUrl(a.images);
            row.isAiMarked = isAi(artistId, artistName);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubeArtists) {
        rows.reserve(results.artists.size());
        for (const auto& a : results.artists) {
            ot::ui::SearchResultRowState row;
            row.kind = "artist";
            row.artistId = a.id;
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            row.artist = ot::core::toWide(!a.disambiguation.empty() ? a.disambiguation : "Artist");
            row.coverSource = firstCatalogImageUrl(a.images);
            row.isAiMarked = isAi(a.id, a.name);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    if (mode == ot::ui::SearchFilterMode::YouTubePlaylists) {
        rows.reserve(results.playlists.size());
        for (const auto& p : results.playlists) {
            ot::ui::SearchResultRowState row;
            row.kind = "playlist";
            row.browseId = p.id;
            row.title = ot::core::toWide(p.name);
            row.artist = ot::core::toWide(p.ownerName.empty() ? "Playlist" : p.ownerName);
            row.coverSource = firstCatalogImageUrl(p.images);
            rows.push_back(std::move(row));
        }
        return rows;
    }
    rows.reserve(results.tracks.size() + results.albums.size() + results.artists.size());
    for (const auto& t : results.tracks) {
        ot::ui::SearchResultRowState row;
        row.videoId = t.videoId;
        row.kind = mode == ot::ui::SearchFilterMode::MusicBrainz ? "musicbrainz" : "song";
        row.browseId = t.id;
        row.title = ot::core::toWide(t.name);
        const std::string artistName = catalogArtistsText(t.artists);
        const std::string artistId = t.artists.empty() ? std::string{} : t.artists.front().id;
        row.artistId = artistId;
        row.artist = ot::core::toWide(artistName);
        row.album = ot::core::toWide(t.album.name);
        row.durationMs = t.durationMs;
        row.duration = formatDurationMs(t.durationMs);
        row.coverSource = firstCatalogImageUrl(t.album.images);
        row.isAiMarked = isAi(artistId, artistName);
        rows.push_back(std::move(row));
    }
    if (mode == ot::ui::SearchFilterMode::MusicBrainz) {
        for (const auto& a : results.albums) {
            ot::ui::SearchResultRowState row;
            row.kind = "musicbrainz";
            row.browseId = a.id;
            row.title = ot::core::toWide(a.name);
            const std::string artistName = catalogArtistsText(a.artists);
            row.artist = ot::core::toWide(artistName.empty() ? "Release Group" : artistName);
            row.album = ot::core::toWide(a.year());
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

std::vector<ot::ui::SearchResultRowState> searchLocalResults(const ot::ui::ShellState& state,
                                                             std::wstring_view query) {
    const auto fold = [](std::wstring value) {
        std::transform(value.begin(), value.end(), value.begin(), [](wchar_t c) {
            return static_cast<wchar_t>(std::towlower(c));
        });
        return value;
    };
    const std::wstring needle = fold(std::wstring(query));
    std::vector<ot::ui::SearchResultRowState> rows;
    std::unordered_set<std::wstring> seen;
    const auto append = [&](std::wstring id, std::wstring path, std::wstring title, std::wstring artist,
                            std::wstring album, std::wstring cover, int64_t durationMs) {
        if (path.empty()) return;
        const std::wstring key = fold(path);
        const std::wstring haystack = fold(title + L"\n" + artist + L"\n" + album + L"\n" + path);
        if (haystack.find(needle) == std::wstring::npos) return;
        if (!seen.insert(key).second) return;
        ot::ui::SearchResultRowState row;
        row.kind = "song";
        row.browseId = ot::core::toUtf8(id.empty() ? path : id);
        row.title = std::move(title);
        row.artist = std::move(artist);
        row.album = std::move(album);
        row.localPath = std::move(path);
        row.coverSource = std::move(cover);
        row.durationMs = durationMs;
        row.duration = formatDurationMs(durationMs);
        rows.push_back(std::move(row));
    };
    for (const auto& track : state.likedTracks)
        append(ot::core::toWide(track.id), track.localPath, track.title, track.artist, track.album,
               track.coverSource, track.durationMs);
    for (const auto& track : state.localFileTracks)
        append(ot::core::toWide(track.id), track.path, track.title, track.artist, track.album,
               track.coverSource, track.durationMs);
    for (const auto& download : state.downloads) {
        if (!download.canPlay) continue;
        append(std::to_wstring(download.id), download.filePath, download.title, download.artist, L"",
               download.filePath, download.durationMs);
    }
    return rows;
}

void syncQueueUi(ot::ui::ShellState& state, const ot::core::QueueStore& store) {
    state.queueNames.clear();
    for (const auto& q : store.queues()) state.queueNames.push_back(q.name);
    state.activeQueueIndex = store.activeIndex();
    state.queueRows.clear();
    const auto& q = store.activeQueue();
    state.queueShuffle = q.shuffle;
    state.queueRepeat = q.repeat;
    state.queueRows.reserve(q.order.size());
    for (int oi = 0; oi < static_cast<int>(q.order.size()); ++oi) {
        const int idx = q.order[static_cast<std::size_t>(oi)];
        if (idx < 0 || idx >= static_cast<int>(q.items.size())) continue;
        const auto& item = q.items[static_cast<std::size_t>(idx)];
        ot::ui::QueueDrawerRowState row;
        row.id = item.id;
        row.videoId = item.videoId;
        row.title = ot::core::toWide(item.name);
        row.artist = ot::core::toWide(item.artist);
        row.album = ot::core::toWide(item.album);
        row.localPath = ot::core::toWide(item.localPath);
        row.coverSource = !item.localPath.empty() ? ot::core::toWide(item.localPath) : ot::core::toWide(item.coverUrl);
        row.durationMs = item.durationMs;
        row.bpm = item.bpm;
        row.current = (oi == q.currentOrderIndex);
        state.queueRows.push_back(std::move(row));
    }
}

void syncSnoozeUi(ot::ui::ShellState& state, const ot::core::SnoozeStore& snooze) {
    state.snoozedTrackIds.clear();
    const int64_t now = ot::core::nowUnixSeconds();
    const auto& map = snooze.untilMap();
    state.snoozedTrackIds.reserve(map.size());
    for (const auto& [id, until] : map) {
        if (until > now) state.snoozedTrackIds.push_back(id);
    }
}

void syncAiMarkers(ot::ui::ShellState& state, const ot::core::ContentFilterStore* contentFilter) {
    for (auto& row : state.searchResults) {
        row.isAiMarked = contentFilter && contentFilter->isCertainAi({row.artistId, ot::core::toUtf8(row.artist)});
    }
}

bool refreshSearchResults(ot::ui::ShellState& state, ot::audio::YouTubeCatalogSearch& search,
                          const ot::core::ContentFilterStore* contentFilter) {
    if (state.searchFilter != ot::ui::SearchFilterMode::YouTubeSongs) return false;
    const auto snapshot = search.snapshot();
    std::vector<ot::ui::SearchResultRowState> rows;
    rows.reserve(snapshot.results.size());
    for (const auto& item : snapshot.results) {
        ot::ui::SearchResultRowState row;
        row.videoId = item.videoId;
        row.title = ot::core::toWide(item.title);
        row.artist = ot::core::toWide(item.artist);
        row.duration = formatDurationMs(item.durationMs);
        row.durationMs = item.durationMs;
        row.kind = "song";
        if (!item.videoId.empty()) {
            row.coverSource = L"https://i.ytimg.com/vi/" + ot::core::toWide(item.videoId) + L"/hqdefault.jpg";
        }
        row.isAiMarked = contentFilter && contentFilter->isCertainAi({"", item.artist});
        rows.push_back(std::move(row));
    }
    const std::wstring error = ot::core::toWide(snapshot.error);
    const bool hasMore = !rows.empty() && ot::core::toWide(snapshot.query).size() >= 2;
    if (rows == state.searchResults && error == state.searchError && snapshot.searching == state.searchInProgress &&
        hasMore == state.searchHasMore)
        return false;
    state.searchResults = std::move(rows);
    state.searchError = error;
    state.searchInProgress = snapshot.searching;
    state.searchHasMore = hasMore;
    state.searchLoadingMore = false;
    return true;
}

bool refreshLikedTrackRows(ot::ui::ShellState& state, const ot::core::LikedTracksStore& store,
                           const fs::path& bpmStorePath) {
    std::vector<ot::ui::LikedTrackRowState> rows;
    const auto tracks = store.tracks();
    rows.reserve(tracks.size());
    for (const auto& track : tracks) {
        ot::ui::LikedTrackRowState row;
        row.id = track.id;
        row.title = ot::core::toWide(track.title);
        row.artist = ot::core::toWide(track.artist);
        row.album = ot::core::toWide(track.album);
        row.localPath = ot::core::toWide(track.localPath);
        row.durationMs = track.durationMs;
        row.coverSource = row.localPath;
        row.addedAtUnix = track.addedAtUnix;
        if (!bpmStorePath.empty()) {
            if (const auto bpmEntry = ot::audio::readBpmEntry(bpmStorePath, track.id)) {
                row.bpm = bpmEntry->bpm;
                row.camelotKey = ot::core::toWide(bpmEntry->camelot);
                row.musicalKey = ot::core::toWide(bpmEntry->musicalKey);
            }
        }
        rows.push_back(std::move(row));
    }
    if (rows == state.likedTracks) return false;
    state.likedTracks = std::move(rows);
    ++state.collectionDataRevision;
    return true;
}

bool refreshLocalPlaylistRows(ot::ui::ShellState& state, const ot::core::LocalPlaylistStore& store) {
    using Json = nlohmann::json;
    std::vector<ot::ui::LocalPlaylistRowState> rows;
    rows.reserve(store.playlists().size());
    const auto stringField = [](const Json& value, const char* key) {
        const auto field = value.find(key);
        return field != value.end() && field->is_string() ? field->get<std::string>() : std::string{};
    };
    for (const Json& playlist : store.playlists()) {
        ot::ui::LocalPlaylistRowState row;
        row.id = stringField(playlist, "id");
        row.name = ot::core::toWide(stringField(playlist, "name"));
        row.description = ot::core::toWide(stringField(playlist, "description"));
        const auto images = playlist.find("images");
        if (images != playlist.end() && images->is_array() && !images->empty() && images->front().is_object()) {
            const Json& image = images->front();
            const std::string url = stringField(image, "url");
            if (!url.empty() && url.find("://") == std::string::npos) row.coverPath = ot::core::toWide(url);
            const auto width = image.find("width");
            const auto height = image.find("height");
            if (width != image.end() && width->is_number_unsigned()) row.coverWidth = width->get<uint32_t>();
            else if (width != image.end() && width->is_number_integer())
                row.coverWidth = static_cast<uint32_t>((std::max<int64_t>)(0, width->get<int64_t>()));
            if (height != image.end() && height->is_number_unsigned()) row.coverHeight = height->get<uint32_t>();
            else if (height != image.end() && height->is_number_integer())
                row.coverHeight = static_cast<uint32_t>((std::max<int64_t>)(0, height->get<int64_t>()));
        }
        const auto tracks = playlist.find("tracks");
        if (tracks != playlist.end() && tracks->is_array()) {
            row.tracks.reserve(tracks->size());
            for (const Json& track : *tracks) {
                if (!track.is_object()) continue;
                ot::ui::PlaylistTrackRowState item;
                item.id = stringField(track, "id");
                item.title = ot::core::toWide(stringField(track, "name"));
                item.localPath = ot::core::toWide(stringField(track, "localPath"));
                const auto duration = track.find("durationMs");
                if (duration != track.end() && duration->is_number_integer())
                    item.durationMs = duration->get<int64_t>();
                const auto artists = track.find("artists");
                if (artists != track.end() && artists->is_array()) {
                    for (const Json& artist : *artists) {
                        if (!artist.is_object()) continue;
                        const std::string name = stringField(artist, "name");
                        if (name.empty()) continue;
                        if (!item.artist.empty()) item.artist += L", ";
                        item.artist += ot::core::toWide(name);
                    }
                }
                const auto album = track.find("album");
                if (album != track.end() && album->is_object()) {
                    item.album = ot::core::toWide(stringField(*album, "name"));
                    const auto trackImages = album->find("images");
                    if (trackImages != album->end() && trackImages->is_array() && !trackImages->empty() && trackImages->front().is_object())
                        item.cover = ot::core::toWide(stringField(trackImages->front(), "url"));
                }
                const auto explicitValue = track.find("explicit");
                if (explicitValue != track.end() && explicitValue->is_boolean()) item.explicitContent = explicitValue->get<bool>();
                row.tracks.push_back(std::move(item));
            }
        }
        rows.push_back(std::move(row));
    }
    if (rows == state.localPlaylists) return false;
    state.localPlaylists = std::move(rows);
    const auto selected = std::find_if(state.localPlaylists.begin(), state.localPlaylists.end(),
        [&](const auto& playlist) { return playlist.id == state.selectedPlaylistId; });
    state.selectedPlaylistIndex = selected == state.localPlaylists.end()
        ? 0 : static_cast<std::size_t>(selected - state.localPlaylists.begin());
    ++state.collectionDataRevision;
    return true;
}

void loadLyricsForTrack(ot::ui::ShellState& state, const std::string& trackPath) {
    if (state.lyricsDirty && !state.lyricsPath.empty()) {
        if (ot::lyrics::writeLrcFile(fs::path(state.lyricsPath), state.lyricsDocument,
                                     state.lyricsEditor.lines())) {
            ot::ui::pushToast(state, ot::ui::ToastKind::Success, ot::core::trW(L"Lyrics saved to the previous track's sidecar."),
                              ot::core::nowUnixMs());
        } else {
            ot::ui::pushToast(state, ot::ui::ToastKind::Error,
                              ot::core::trW(L"Could not save the previous track's edited lyrics."), ot::core::nowUnixMs());
        }
    }
    state.lyricsDocument = {};
    state.lyricsEditor.load({});
    state.lyricsPath.clear();
    state.lyricsTextEntry.clear();
    state.lyricsSelectedLine = 0;
    state.lyricsHasFirstAnchor = false;
    state.lyricsHasSecondAnchor = false;
    state.lyricsCurrentLine = std::numeric_limits<std::size_t>::max();
    state.lyricsDirty = false;
    state.lyricsTextFocused = false;
    if (trackPath.empty()) {
        state.lyricsStatus = L"Play a local track to load its .lrc sidecar.";
        return;
    }

    fs::path sidecar(ot::core::toWide(trackPath));
    sidecar.replace_extension(L".lrc");
    state.lyricsPath = sidecar.wstring();
    std::error_code ec;
    if (!fs::exists(sidecar, ec) && !ec) {
        state.lyricsStatus = L"No local .lrc sidecar. Add lines below to create one.";
        return;
    }
    const auto document = ot::lyrics::readLrcFile(sidecar);
    if (!document || !state.lyricsEditor.load(document->lines)) {
        state.lyricsStatus = L"The local .lrc sidecar could not be parsed.";
        return;
    }
    state.lyricsDocument = *document;
    if (!state.lyricsEditor.lines().empty()) state.lyricsTextEntry = state.lyricsEditor.lines().front().text;
    state.lyricsStatus = L"Loaded the local .lrc sidecar.";
}

bool refreshPlaybackState(ot::ui::ShellState& state, ot::audio::PlaybackController& playback,
                          const ot::core::LikedTracksStore& likedTracks) {
    const auto snapshot = playback.snapshot();
    const std::wstring title = ot::core::toWide(snapshot.title);
    const std::wstring artist = ot::core::toWide(snapshot.artist);
    const std::wstring error = ot::core::toWide(snapshot.error);
    const std::string trackPath = snapshot.active && !snapshot.file.empty()
                                      ? ot::core::toUtf8(snapshot.file.wstring())
                                      : std::string();
    if (const wchar_t* mode = _wgetenv(L"OMNITUNE_BATCH3_FIXTURE");
        mode && std::wstring_view(mode) == L"radio-active" && !ot::app::qa::fixtureRoot().empty()) return false;
    const bool activeRadio = snapshot.active && snapshot.radio;
    const std::string trackId = !snapshot.trackId.empty()
                                    ? snapshot.trackId
                                    : snapshot.active
                                          ? (trackPath == state.currentTrackPath ? state.currentTrackId
                                                                                 : ot::core::localTrackId(snapshot.file))
                                          : std::string();
    const bool trackChanged = state.currentTrackPath != trackPath || state.currentTrackId != trackId ||
                              state.playbackIsRadio != activeRadio;
    if (trackChanged) loadLyricsForTrack(state, trackPath);
    const auto lyricPreview = snapshot.active
                                  ? ot::lyrics::previewAt(state.lyricsEditor.lines(), snapshot.positionMs)
                                  : ot::lyrics::SyncPreview{};
    const std::size_t currentLyricsLine = lyricPreview.currentLine;
    const auto& miniLyrics = lyricPreview.lines;
    ot::core::LikedTrack currentTrack;
    currentTrack.id = trackId;
    currentTrack.title = snapshot.title;
    currentTrack.artist = snapshot.artist;
    currentTrack.localPath = snapshot.active ? ot::core::toUtf8(snapshot.file.wstring()) : std::string();
    const bool currentTrackLiked = snapshot.active && !activeRadio && likedTracks.isLiked(currentTrack);
    const bool radioCurrentFavorite =
        activeRadio && std::any_of(state.radioFavorites.begin(), state.radioFavorites.end(),
                                   [&](const auto& station) { return snapshot.trackId == "radio:" + station.id; });
    const int64_t bufferedMs = snapshot.active && snapshot.durationMs > 0 ? snapshot.durationMs : 0;
    const std::wstring coverSource = !snapshot.coverSource.empty()
                                         ? snapshot.coverSource
                                         : (snapshot.active && !trackPath.empty()
                                                ? ot::core::toWide(trackPath)
                                                : std::wstring());
    std::optional<ot::gfx::Color> nextAccent;
    if (!coverSource.empty()) {
        if (const auto cover = ot::gfx::CoverImageCache::get().request(coverSource, 256); cover && cover->accent) {
            nextAccent = cover->accent;
        } else {
            nextAccent = ot::gfx::CoverImageCache::get().accentOf(coverSource);
        }
    }
    const bool nextAccentAvailable = nextAccent.has_value();
    const bool accentChanged =
        state.coverAccentAvailable != nextAccentAvailable ||
        (nextAccentAvailable &&
         (state.coverAccent.r != nextAccent->r || state.coverAccent.g != nextAccent->g ||
          state.coverAccent.b != nextAccent->b));
    const std::wstring radioStationName = activeRadio ? ot::core::toWide(snapshot.radioStationName) : std::wstring{};
    const std::wstring radioStreamTitle = activeRadio ? ot::core::toWide(snapshot.radioStreamTitle) : std::wstring{};
    const bool previewErrorNow = !snapshot.previewError.empty();
    if (previewErrorNow) {
        ot::ui::pushToast(state, ot::ui::ToastKind::Error, ot::core::toWide(snapshot.previewError),
                          ot::core::nowUnixMs());
    }
    const bool changed = previewErrorNow ||
                         state.previewActive != snapshot.previewActive ||
                         state.previewTrackId != snapshot.previewTrackId ||
                         state.nowPlayingTitle != title || state.nowPlayingArtist != artist ||
                         state.playbackError != error || state.playbackPositionMs != snapshot.positionMs ||
                         state.playbackDurationMs != snapshot.durationMs || state.playbackActive != snapshot.active ||
                         state.playbackPlaying != snapshot.playing || state.playbackConnecting != snapshot.starting ||
                         state.playbackIsRadio != activeRadio || state.playbackBufferedMs != bufferedMs ||
                         state.currentTrackLiked != currentTrackLiked || state.currentTrackId != trackId ||
                         state.radioCurrentFavorite != radioCurrentFavorite ||
                         state.currentTrackPath != trackPath || state.nowPlayingCoverSource != coverSource ||
                         state.radioStationName != radioStationName || state.radioStreamTitle != radioStreamTitle ||
                         state.transitionActive != snapshot.crossfading || state.autoMixActive != snapshot.autoMixing ||
                         accentChanged || state.miniPlayerLyrics != miniLyrics ||
                         state.lyricsCurrentLine != currentLyricsLine;
    if (!changed) return false;
    state.nowPlayingTitle = title;
    state.nowPlayingArtist = artist;
    state.radioStationName = radioStationName;
    state.radioStreamTitle = radioStreamTitle;
    state.transitionActive = snapshot.crossfading;
    state.autoMixActive = snapshot.autoMixing;
    state.audioBadgeText = activeRadio ? L"LIVE"
                                       : ot::audio::PlaybackController::formatAudioBadge(
                                             snapshot.audioCodec, snapshot.audioBitrateKbps);
    state.audioSourceLabel = snapshot.audioSource;
    state.audioBitrateKbps = snapshot.audioBitrateKbps;
    state.previewActive = snapshot.previewActive;
    state.previewTrackId = snapshot.previewTrackId;
    {
        const std::string displayKey = !trackId.empty() ? trackId : ot::core::toUtf8(title);
        if (!displayKey.empty() && displayKey != state.lastDisplayedTrackKey) {
            if (!state.lastDisplayedTrackKey.empty()) {
                state.trackSwapPrevTitle = state.nowPlayingTitle;
                state.trackSwapPrevCover = state.nowPlayingCoverSource;
                state.trackSwapStartMs = state.animationTimeMs;
            }
            state.lastDisplayedTrackKey = displayKey;
        }
    }
    state.playbackError = error;
    state.playbackPositionMs = snapshot.positionMs;
    state.playbackDurationMs = snapshot.durationMs;
    state.playbackBufferedMs = bufferedMs;
    state.playbackActive = snapshot.active;
    state.playbackPlaying = snapshot.playing;
    state.playbackConnecting = snapshot.starting;
    state.playbackIsRadio = activeRadio;
    state.currentTrackId = trackId;
    state.currentTrackPath = trackPath;
    state.nowPlayingCoverSource = coverSource;
    state.coverAccentAvailable = nextAccentAvailable;
    if (nextAccent) state.coverAccent = *nextAccent;
    else state.coverAccent = {};
    state.currentTrackLiked = currentTrackLiked;
    state.radioCurrentFavorite = radioCurrentFavorite;
    state.miniPlayerLyrics = miniLyrics;
    state.lyricsCurrentLine = currentLyricsLine;
    return true;
}

nlohmann::json makePlaylistTrackJson(const ot::ui::PlaylistTrackRowState& t) {
    nlohmann::json obj;
    obj["id"] = t.id.empty() ? ot::core::playlistio::importId(ot::core::toUtf8(t.title), ot::core::toUtf8(t.artist))
                             : t.id;
    obj["name"] = ot::core::toUtf8(t.title);
    if (!t.localPath.empty()) obj["localPath"] = ot::core::toUtf8(t.localPath);
    obj["durationMs"] = t.durationMs;
    obj["explicit"] = t.explicitContent;
    if (!t.artist.empty()) {
        obj["artists"] = nlohmann::json::array({{{"name", ot::core::toUtf8(t.artist)}}});
    }
    if (!t.album.empty() || !t.cover.empty()) {
        nlohmann::json alb = {{"name", ot::core::toUtf8(t.album)}};
        if (!t.cover.empty()) alb["images"] = nlohmann::json::array({{{"url", ot::core::toUtf8(t.cover)}}});
        obj["album"] = std::move(alb);
    }
    return obj;
}

nlohmann::json makePlaylistTrackJsonFromIo(const ot::core::playlistio::TrackRow& r) {
    nlohmann::json obj;
    obj["id"] = r.id;
    obj["name"] = r.title;
    if (!r.localPath.empty()) obj["localPath"] = r.localPath;
    obj["durationMs"] = r.durationMs;
    obj["explicit"] = r.explicitContent;
    if (!r.artist.empty()) obj["artists"] = nlohmann::json::array({{{"name", r.artist}}});
    if (!r.album.empty() || !r.coverUrl.empty()) {
        nlohmann::json alb = {{"name", r.album}};
        if (!r.coverUrl.empty()) alb["images"] = nlohmann::json::array({{{"url", r.coverUrl}}});
        obj["album"] = std::move(alb);
    }
    return obj;
}

bool isAudioDropExt(std::wstring extLower) {
    return extLower == L".mp3" || extLower == L".flac" || extLower == L".m4a" || extLower == L".wav" ||
           extLower == L".ogg" || extLower == L".opus" || extLower == L".wma" || extLower == L".aac" ||
           extLower == L".webm";
}

std::wstring toLowerWide(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

ot::ui::ShellState::AudiobookCardUi toAudiobookCardUi(const ot::core::audiobook::Summary& s,
                                                      double progress, bool saved) {
    ot::ui::ShellState::AudiobookCardUi c;
    c.id = s.id;
    c.title = ot::core::toWide(s.title);
    c.author = ot::core::toWide(s.author);
    c.language = ot::core::toWide(s.language);
    c.coverUrl = ot::core::toWide(s.effectiveCoverUrl());
    c.totalMs = s.totalMs;
    c.progress = progress;
    c.saved = saved;
    return c;
}

void refreshAudiobookSavedUi(ot::ui::ShellState& state, const ot::core::audiobook::AudiobookStore& store) {
    state.audiobookSaved.clear();
    for (const auto& sb : store.savedBooks()) {
        state.audiobookSaved.push_back(toAudiobookCardUi(sb.summary, sb.progressFraction(), true));
    }
}

std::vector<ot::ui::LocalFileTrackState> loadLocalFileCache(const fs::path& cachePath) {
    std::vector<ot::ui::LocalFileTrackState> tracks;
    std::ifstream input(cachePath, std::ios::binary);
    if (!input) return tracks;
    try {
        nlohmann::json document;
        input >> document;
        if (!document.is_array()) return tracks;
        tracks.reserve(document.size());
        for (const auto& item : document) {
            if (!item.is_object()) continue;
            ot::ui::LocalFileTrackState track;
            track.path = ot::core::toWide(item.value("path", std::string{}));
            if (track.path.empty()) continue;
            track.id = item.value("id", ot::core::toUtf8(track.path));
            track.title = ot::core::toWide(item.value("title", std::string{}));
            track.artist = ot::core::toWide(item.value("artist", std::string{}));
            track.album = ot::core::toWide(item.value("album", std::string{}));
            track.albumArtist = ot::core::toWide(item.value("albumArtist", std::string{}));
            track.coverSource = ot::core::toWide(item.value("cover", std::string{}));
            track.durationMs = item.value("durationMs", int64_t{});
            track.sizeBytes = item.value("sizeBytes", uint64_t{});
            track.lastWriteTicks = item.value("lastWriteTicks", int64_t{});
            track.trackNumber = item.value("trackNumber", uint32_t{});
            track.year = item.value("year", uint32_t{});
            if (track.title.empty()) track.title = fs::path(track.path).stem().wstring();
            tracks.push_back(std::move(track));
        }
    } catch (...) {
        tracks.clear();
    }
    return tracks;
}

std::wstring localScanPathKey(fs::path path) {
    std::wstring key = path.lexically_normal().wstring();
    for (wchar_t& ch : key) {
        if (ch == L'/') ch = L'\\';
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (key.size() > 3 && !key.empty() && key.back() == L'\\') key.pop_back();
    return key;
}

bool localPathWithin(const fs::path& path, const fs::path& root) {
    const std::wstring file = localScanPathKey(path);
    const std::wstring folder = localScanPathKey(root);
    if (file == folder) return true;
    return file.size() > folder.size() && file.compare(0, folder.size(), folder) == 0 &&
           (folder.empty() || folder.back() == L'\\' || file[folder.size()] == L'\\');
}

std::wstring localShellString(IPropertyStore* store, REFPROPERTYKEY key) {
    if (!store) return {};
    PROPVARIANT value{};
    ::PropVariantInit(&value);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(key, &value))) {
        if (value.vt == VT_LPWSTR && value.pwszVal) result = value.pwszVal;
        else if (value.vt == VT_BSTR && value.bstrVal) result = value.bstrVal;
        else if (value.vt == (VT_VECTOR | VT_LPWSTR) && value.calpwstr.cElems > 0 && value.calpwstr.pElems[0])
            result = value.calpwstr.pElems[0];
        else if (value.vt == VT_UI4) result = std::to_wstring(value.ulVal);
        else if (value.vt == VT_I4) result = std::to_wstring(value.lVal);
        else if (value.vt == VT_UI2) result = std::to_wstring(value.uiVal);
    }
    ::PropVariantClear(&value);
    return result;
}

uint32_t localShellUnsigned(IPropertyStore* store, REFPROPERTYKEY key) {
    if (!store) return 0;
    PROPVARIANT value{};
    ::PropVariantInit(&value);
    uint32_t result = 0;
    if (SUCCEEDED(store->GetValue(key, &value))) {
        if (value.vt == VT_UI4) result = value.ulVal;
        else if (value.vt == VT_I4 && value.lVal > 0) result = static_cast<uint32_t>(value.lVal);
        else if (value.vt == VT_UI2) result = value.uiVal;
    }
    ::PropVariantClear(&value);
    return result;
}

std::wstring localDirectoryCover(const fs::path& directory) {
    constexpr std::array<const wchar_t*, 6> names{{L"cover.jpg", L"cover.png", L"folder.jpg",
                                                   L"folder.png", L"front.jpg", L"artwork.jpg"}};
    for (const wchar_t* name : names) {
        const fs::path candidate = directory / name;
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec) && !ec) return candidate.wstring();
    }
    return {};
}

ot::ui::LocalFileTrackState readLocalFileMetadata(const fs::path& path, uint64_t sizeBytes,
                                                  int64_t lastWriteTicks, bool& metadataRead) {
    ot::ui::LocalFileTrackState track;
    track.path = path.wstring();
    track.id = ot::core::toUtf8(track.path);
    track.sizeBytes = sizeBytes;
    track.lastWriteTicks = lastWriteTicks;
    track.title = path.stem().wstring();
    track.artist = L"Unknown artist";
    track.album = L"Local Files";
    track.coverSource = localDirectoryCover(path.parent_path());

    HRESULT result = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitialize = SUCCEEDED(result);
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    const HRESULT opened = ::SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                                IID_PPV_ARGS(store.GetAddressOf()));
    if (SUCCEEDED(opened) && store) {
        const std::wstring title = localShellString(store.Get(), PKEY_Title);
        const std::wstring artist = localShellString(store.Get(), PKEY_Music_Artist);
        const std::wstring album = localShellString(store.Get(), PKEY_Music_AlbumTitle);
        const std::wstring albumArtist = localShellString(store.Get(), PKEY_Music_AlbumArtist);
        if (!title.empty()) track.title = title;
        if (!artist.empty()) track.artist = artist;
        if (!album.empty()) track.album = album;
        if (!albumArtist.empty()) track.albumArtist = albumArtist;
        track.trackNumber = localShellUnsigned(store.Get(), PKEY_Music_TrackNumber);
        track.year = localShellUnsigned(store.Get(), PKEY_Media_Year);
        PROPVARIANT duration{};
        ::PropVariantInit(&duration);
        if (SUCCEEDED(store->GetValue(PKEY_Media_Duration, &duration))) {
            if (duration.vt == VT_UI8) track.durationMs = static_cast<int64_t>(duration.uhVal.QuadPart / 10'000ull);
            else if (duration.vt == VT_I8 && duration.hVal.QuadPart > 0)
                track.durationMs = static_cast<int64_t>(duration.hVal.QuadPart / 10'000ll);
        }
        ::PropVariantClear(&duration);
        metadataRead = true;
    }
    if (uninitialize) ::CoUninitialize();

    const std::size_t separator = track.title.find(L" - ");
    if (track.artist == L"Unknown artist" && separator != std::wstring::npos) {
        track.artist = track.title.substr(0, separator);
        track.title = track.title.substr(separator + 3);
    }
    return track;
}

LocalFilesCompletion scanLocalFiles(const std::vector<std::wstring>& roots, const fs::path& cachePath) {
    LocalFilesCompletion completion;
    std::unordered_map<std::wstring, ot::ui::LocalFileTrackState> previous;
    for (auto& item : loadLocalFileCache(cachePath))
        previous.emplace(localScanPathKey(item.path), std::move(item));

    constexpr std::size_t kMaxTracks = 50'000;
    constexpr std::array<std::wstring_view, 8> extensions{{L".mp3", L".flac", L".m4a", L".aac",
                                                           L".wav", L".wma", L".ogg", L".opus"}};
    std::unordered_map<std::wstring, std::wstring> directoryCovers;
    std::vector<fs::path> missingRoots;
    std::error_code ec;
    for (const std::wstring& rootText : roots) {
        const fs::path root(rootText);
        if (!fs::is_directory(root, ec) || ec) {
            completion.missingFolders.push_back(rootText);
            missingRoots.push_back(root);
            ec.clear();
            continue;
        }
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        if (ec) {
            ++completion.failed;
            ec.clear();
            continue;
        }
        for (; it != end && completion.tracks.size() < kMaxTracks; it.increment(ec)) {
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const fs::directory_entry entry = *it;
            const bool symlink = entry.is_symlink(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            if (symlink) {
                if (entry.is_directory(ec)) it.disable_recursion_pending();
                ec.clear();
                continue;
            }
            if (entry.is_directory(ec)) { ec.clear(); continue; }
            if (ec) { ++completion.failed; ec.clear(); continue; }
            if (!entry.is_regular_file(ec)) { ec.clear(); continue; }
            const fs::path path = entry.path();
            std::wstring extension = path.extension().wstring();
            for (wchar_t& ch : extension) ch = static_cast<wchar_t>(std::towlower(ch));
            if (std::find(extensions.begin(), extensions.end(), extension) == extensions.end()) continue;
            const DWORD attributes = ::GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_OFFLINE) != 0 ||
                (attributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS) != 0) continue;
            const uint64_t size = entry.file_size(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const auto writeTime = entry.last_write_time(ec);
            if (ec) { ++completion.failed; ec.clear(); continue; }
            const int64_t ticks = static_cast<int64_t>(writeTime.time_since_epoch().count());
            const std::wstring key = localScanPathKey(path);
            const auto cached = previous.find(key);
            if (cached != previous.end() && cached->second.sizeBytes == size && cached->second.lastWriteTicks == ticks) {
                completion.tracks.push_back(cached->second);
                ++completion.reused;
            } else {
                bool metadataRead = false;
                auto track = readLocalFileMetadata(path, size, ticks, metadataRead);
                const std::wstring parentKey = localScanPathKey(path.parent_path());
                auto [cover, inserted] = directoryCovers.try_emplace(parentKey);
                if (inserted) cover->second = track.coverSource;
                else if (track.coverSource.empty()) track.coverSource = cover->second;
                if (metadataRead) ++completion.read;
                else ++completion.failed;
                completion.tracks.push_back(std::move(track));
            }
        }
        if (completion.tracks.size() >= kMaxTracks) break;
    }

    for (const auto& [key, track] : previous) {
        if (std::any_of(completion.tracks.begin(), completion.tracks.end(), [&](const auto& item) {
                return localScanPathKey(item.path) == key;
            })) continue;
        const fs::path path(track.path);
        if (std::any_of(missingRoots.begin(), missingRoots.end(), [&](const fs::path& root) {
                return localPathWithin(path, root);
            })) {
            completion.tracks.push_back(track);
            ++completion.carried;
        }
    }
    std::stable_sort(completion.tracks.begin(), completion.tracks.end(), [](const auto& left, const auto& right) {
        if (left.album != right.album) return left.album < right.album;
        if (left.artist != right.artist) return left.artist < right.artist;
        if (left.trackNumber != right.trackNumber && left.trackNumber != 0 && right.trackNumber != 0)
            return left.trackNumber < right.trackNumber;
        return left.title < right.title;
    });

    nlohmann::json document = nlohmann::json::array();
    for (const auto& track : completion.tracks) {
        document.push_back({{"id", track.id}, {"path", ot::core::toUtf8(track.path)},
                            {"title", ot::core::toUtf8(track.title)}, {"artist", ot::core::toUtf8(track.artist)},
                            {"album", ot::core::toUtf8(track.album)},
                            {"albumArtist", ot::core::toUtf8(track.albumArtist)},
                            {"cover", ot::core::toUtf8(track.coverSource)},
                            {"durationMs", track.durationMs}, {"sizeBytes", track.sizeBytes},
                            {"lastWriteTicks", track.lastWriteTicks}, {"trackNumber", track.trackNumber},
                            {"year", track.year}});
    }
    std::error_code writeError;
    fs::create_directories(cachePath.parent_path(), writeError);
    if (!writeError) {
        fs::path temporary = cachePath;
        temporary += L".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (output) output << document.dump(2);
            else writeError = std::make_error_code(std::errc::io_error);
        }
        if (!writeError && !::MoveFileExW(temporary.c_str(), cachePath.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            writeError = std::error_code(static_cast<int>(::GetLastError()), std::system_category());
    }
    if (writeError) completion.status = L"Index updated, but its cache could not be saved.";
    else if (completion.tracks.empty()) completion.status = roots.empty()
        ? L"Add a music folder to build your local index."
        : L"No supported audio files were found in the watched folders.";
    else completion.status = L"Indexed " + std::to_wstring(completion.tracks.size()) + L" local tracks.";
    if (completion.tracks.size() == kMaxTracks)
        completion.status += L" The 50,000 track indexing limit was reached.";
    return completion;
}

} // namespace ot::app
