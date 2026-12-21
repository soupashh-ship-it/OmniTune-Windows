#include "core/LocalPlaylistStore.h"

#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <unordered_set>

namespace ot::core {
namespace {

using Json = nlohmann::json;

Json* findMutable(std::vector<Json>& playlists, std::string_view id) {
    const auto found = std::find_if(playlists.begin(), playlists.end(), [id](const Json& playlist) {
        const auto field = playlist.find("id");
        return field != playlist.end() && field->is_string() && field->get_ref<const std::string&>() == id;
    });
    return found == playlists.end() ? nullptr : &*found;
}

const Json* findRecord(const std::vector<Json>& playlists, std::string_view id) {
    const auto found = std::find_if(playlists.begin(), playlists.end(), [id](const Json& playlist) {
        const auto field = playlist.find("id");
        return field != playlist.end() && field->is_string() && field->get_ref<const std::string&>() == id;
    });
    return found == playlists.end() ? nullptr : &*found;
}

std::string makeId(const std::vector<Json>& playlists) {
    static constexpr char digits[] = "0123456789abcdef";
    for (int attempt = 0; attempt < 8; ++attempt) {
        std::array<uint8_t, 6> random{};
        if (::BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
            return {};
        std::string id = "local:";
        id.reserve(18);
        for (const uint8_t byte : random) {
            id.push_back(digits[byte >> 4]);
            id.push_back(digits[byte & 0x0f]);
        }
        if (!findRecord(playlists, id)) return id;
    }
    return {};
}

std::string trim(std::string value) {
    const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    const auto first = std::find_if_not(value.begin(), value.end(), space);
    const auto last = std::find_if_not(value.rbegin(), value.rend(), space).base();
    if (first >= last) return {};
    return std::string(first, last);
}

std::size_t trackCount(const Json& playlist) {
    const auto tracks = playlist.find("tracks");
    return tracks != playlist.end() && tracks->is_array() ? tracks->size() : 0;
}

void updateCount(Json& playlist) {
    const auto found = playlist.find("tracks");
    if (found == playlist.end() || !found->is_array()) playlist["tracks"] = Json::array();
    playlist["totalTracks"] = trackCount(playlist);
}

void updateImagesFromTracks(Json& playlist) {
    const auto images = playlist.find("images");
    if (images != playlist.end() && images->is_array() && !images->empty()) return;
    const auto tracks = playlist.find("tracks");
    if (tracks == playlist.end() || !tracks->is_array()) return;
    for (const auto& track : *tracks) {
        const auto album = track.is_object() ? track.find("album") : Json::const_iterator{};
        if (!track.is_object() || album == track.end() || !album->is_object()) continue;
        const auto albumImages = album->find("images");
        if (albumImages != album->end() && albumImages->is_array() && !albumImages->empty()) {
            playlist["images"] = Json::array({albumImages->front()});
            return;
        }
    }
}

} // namespace

bool LocalPlaylistStore::load(const fs::path& file) {
    _file = file;
    _playlists.clear();
    _ready = false;
    const auto contents = readFileUtf8(file);
    if (!contents) {
        std::error_code ec;
        if (!fs::exists(file, ec) && !ec) {
            _ready = true;
            return true;
        }
        Log::warn("LocalPlaylistStore", "could not read local playlists file; recovering only if backup succeeds");
        _ready = backupCorrupt(file).has_value();
        return false;
    }

    const Json parsed = Json::parse(*contents, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_array() ||
        !std::all_of(parsed.begin(), parsed.end(), [](const Json& value) { return value.is_object(); })) {
        Log::warn("LocalPlaylistStore", "corrupt local playlists JSON; backing up before recovering empty store");
        _ready = backupCorrupt(file).has_value();
        return false;
    }
    _playlists.assign(parsed.begin(), parsed.end());
    _ready = true;
    return true;
}

bool LocalPlaylistStore::save() const {
    if (!_ready || _file.empty()) return false;
    Json document = Json::array();
    for (const auto& playlist : _playlists) document.push_back(playlist);
    return writeFileUtf8(_file, document.dump(2), true);
}

const nlohmann::json* LocalPlaylistStore::find(std::string_view id) const {
    return findRecord(_playlists, id);
}

std::optional<std::string> LocalPlaylistStore::create(std::string name, const std::vector<Json>& tracks) {
    if (!_ready) return std::nullopt;
    std::string id = makeId(_playlists);
    if (id.empty()) return std::nullopt;
    Json playlist = {
        {"id", id}, {"name", std::move(name)}, {"description", ""}, {"images", Json::array()},
        {"totalTracks", tracks.size()}, {"createdAt", nowUnixSeconds()}, {"countKnown", true},
        {"ownerId", ""}, {"ownerName", ""}, {"editable", true}, {"owned", true},
        {"folderId", nullptr}, {"continuationToken", ""}, {"continuationInUrl", true}, {"tracks", tracks}
    };
    _playlists.insert(_playlists.begin(), std::move(playlist));
    if (!save()) {
        _playlists.erase(_playlists.begin());
        return std::nullopt;
    }
    return id;
}

bool LocalPlaylistStore::updateDetails(std::string_view id, std::string name, std::string description) {
    if (!_ready) return false;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist) return false;
    Json previous = *playlist;
    name = trim(std::move(name));
    if (!name.empty()) (*playlist)["name"] = std::move(name);
    (*playlist)["description"] = trim(std::move(description));
    if (save()) return true;
    *playlist = std::move(previous);
    return false;
}

bool LocalPlaylistStore::updateCover(std::string_view id, std::string imageUrl, uint32_t width, uint32_t height) {
    if (!_ready || (imageUrl.empty() && (width != 0 || height != 0)) ||
        (!imageUrl.empty() && (width == 0 || height == 0 || width > 8192 || height > 8192)))
        return false;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist) return false;
    Json previous = *playlist;
    if (imageUrl.empty()) {
        (*playlist)["images"] = Json::array();
    } else {
        (*playlist)["images"] = Json::array({{{"url", std::move(imageUrl)}, {"width", width}, {"height", height}}});
    }
    if (save()) return true;
    *playlist = std::move(previous);
    return false;
}

bool LocalPlaylistStore::addTracks(std::string_view id, const std::vector<Json>& tracks) {
    if (!_ready || tracks.empty()) return false;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist) return false;
    Json previous = *playlist;
    if (!playlist->contains("tracks") || !(*playlist)["tracks"].is_array()) (*playlist)["tracks"] = Json::array();
    for (const auto& source : tracks) {
        if (!source.is_object()) continue;
        Json track = source;
        track["addedAt"] = nowUnixSeconds();
        (*playlist)["tracks"].push_back(std::move(track));
    }
    updateCount(*playlist);
    updateImagesFromTracks(*playlist);
    if (save()) return true;
    *playlist = std::move(previous);
    return false;
}

std::vector<RemovedPlaylistTrack> LocalPlaylistStore::removeTracks(
    std::string_view id, const std::vector<std::size_t>& indices) {
    std::vector<RemovedPlaylistTrack> removed;
    if (!_ready) return removed;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist || !playlist->contains("tracks") || !(*playlist)["tracks"].is_array()) return removed;
    Json previous = *playlist;
    const std::size_t count = (*playlist)["tracks"].size();
    std::vector<std::size_t> unique;
    unique.reserve(indices.size());
    for (const std::size_t index : indices)
        if (index < count && std::find(unique.begin(), unique.end(), index) == unique.end()) unique.push_back(index);
    std::sort(unique.begin(), unique.end());
    if (unique.empty()) return removed;
    for (const std::size_t index : unique) removed.push_back({index, (*playlist)["tracks"][index]});
    for (auto it = unique.rbegin(); it != unique.rend(); ++it) (*playlist)["tracks"].erase(*it);
    updateCount(*playlist);
    if (!save()) {
        *playlist = std::move(previous);
        return {};
    }
    return removed;
}

bool LocalPlaylistStore::reinsertTracks(std::string_view id, const std::vector<RemovedPlaylistTrack>& tracks) {
    if (!_ready || tracks.empty()) return false;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist) return false;
    Json previous = *playlist;
    if (!playlist->contains("tracks") || !(*playlist)["tracks"].is_array()) (*playlist)["tracks"] = Json::array();
    for (const auto& item : tracks) {
        const std::size_t target = std::min(item.index, (*playlist)["tracks"].size());
        (*playlist)["tracks"].insert((*playlist)["tracks"].begin() + static_cast<Json::difference_type>(target),
                                     item.track);
    }
    updateCount(*playlist);
    updateImagesFromTracks(*playlist);
    if (save()) return true;
    *playlist = std::move(previous);
    return false;
}

bool LocalPlaylistStore::reorderTracks(std::string_view id, const std::vector<std::size_t>& order) {
    if (!_ready) return false;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist || !playlist->contains("tracks") || !(*playlist)["tracks"].is_array()) return false;
    Json previous = *playlist;
    const Json& current = (*playlist)["tracks"];
    if (order.size() != current.size()) return false;
    std::vector<bool> used(current.size(), false);
    Json reordered = Json::array();
    reordered.get_ref<Json::array_t&>().reserve(order.size());
    for (const std::size_t index : order) {
        if (index >= current.size() || used[index]) return false;
        used[index] = true;
        reordered.push_back(current[index]);
    }
    (*playlist)["tracks"] = std::move(reordered);
    updateCount(*playlist);
    if (save()) return true;
    *playlist = std::move(previous);
    return false;
}

std::optional<std::vector<std::size_t>> LocalPlaylistStore::moveTrack(
    std::string_view id, std::size_t source, std::size_t destination) {
    const Json* playlist = findRecord(_playlists, id);
    if (!_ready || !playlist || !playlist->contains("tracks") || !(*playlist)["tracks"].is_array())
        return std::nullopt;
    const std::size_t count = (*playlist)["tracks"].size();
    if (source >= count || destination >= count) return std::nullopt;

    std::vector<std::size_t> order(count);
    for (std::size_t index = 0; index < count; ++index) order[index] = index;
    const std::size_t moved = order[source];
    order.erase(order.begin() + static_cast<std::ptrdiff_t>(source));
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(destination), moved);
    std::vector<std::size_t> inverse(count);
    for (std::size_t position = 0; position < count; ++position) inverse[order[position]] = position;
    if (source != destination && !reorderTracks(id, order)) return std::nullopt;
    return inverse;
}

std::size_t LocalPlaylistStore::removeDuplicates(std::string_view id) {
    if (!_ready) return 0;
    Json* playlist = findMutable(_playlists, id);
    if (!playlist || !playlist->contains("tracks") || !(*playlist)["tracks"].is_array()) return 0;
    Json previous = *playlist;
    const Json& current = (*playlist)["tracks"];
    Json deduped = Json::array();
    std::vector<std::string> seen;
    seen.reserve(current.size());
    std::size_t removed = 0;
    for (const auto& t : current) {
        std::string key;
        if (t.is_object()) {
            const std::string tid = t.value("id", std::string{});
            if (!tid.empty()) {
                key = "id:" + tid;
            } else {
                key = "ta:" + t.value("name", std::string{}) + "|" + t.value("artist", std::string{});
            }
        }
        if (!key.empty() && std::find(seen.begin(), seen.end(), key) != seen.end()) {
            ++removed;
            continue;
        }
        if (!key.empty()) seen.push_back(std::move(key));
        deduped.push_back(t);
    }
    if (removed == 0) return 0;
    (*playlist)["tracks"] = std::move(deduped);
    updateCount(*playlist);
    if (save()) return removed;
    *playlist = std::move(previous);
    return 0;
}

bool LocalPlaylistStore::deletePlaylist(std::string_view id) {
    if (!_ready) return false;
    const auto before = _playlists.size();
    const auto previous = _playlists;
    std::erase_if(_playlists, [id](const Json& playlist) {
        const auto field = playlist.find("id");
        return field != playlist.end() && field->is_string() && field->get_ref<const std::string&>() == id;
    });
    if (_playlists.size() == before) return false;
    if (save()) return true;
    _playlists = previous;
    return false;
}

} // namespace ot::core
