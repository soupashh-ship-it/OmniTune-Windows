#include "core/BlacklistStore.h"

#include "core/TasteModel.h"
#include "core/Util.h"

#include <windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace ot::core {

using nlohmann::json;

namespace {

bool atomicWriteFile(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp = path.wstring() + L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) return false;
    }
    return ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

} // namespace

bool BlacklistStore::isTrackBlocked(std::string_view trackId, std::string_view title,
                                    std::string_view artist, int durationMs) const {
    const std::string fTitle = TasteModel::foldKey(title);
    const std::string fArtist = TasteModel::foldKey(artist);
    for (const auto& e : tracks_) {
        if (!trackId.empty() && !e.id.empty() && e.id == trackId) return true;
        if (fTitle.empty() || fArtist.empty()) continue;
        if (TasteModel::foldKey(e.name) == fTitle && TasteModel::foldKey(e.artist) == fArtist) {
            if (durationMs > 0 && e.durationMs > 0) {
                if (std::abs(durationMs - e.durationMs) <= 3000) return true;
            } else {
                return true;
            }
        }
    }
    return false;
}

bool BlacklistStore::isArtistBlocked(std::string_view artistId, std::string_view artistName) const {
    const std::string fName = TasteModel::foldKey(artistName);
    for (const auto& e : artists_) {
        if (!artistId.empty() && !e.id.empty() && e.id == artistId) return true;
        if (!fName.empty() && TasteModel::foldKey(e.name) == fName) return true;
    }
    return false;
}

bool BlacklistStore::isBlocked(std::string_view trackId, std::string_view title,
                               std::string_view artistId, std::string_view artistName,
                               int durationMs) const {
    return isTrackBlocked(trackId, title, artistName, durationMs) || isArtistBlocked(artistId, artistName);
}

void BlacklistStore::blockTrack(BlacklistEntry entry, int64_t nowUnix) {
    if (entry.id.empty() && entry.name.empty()) return;
    if (entry.addedAtUnix <= 0) entry.addedAtUnix = nowUnix > 0 ? nowUnix : nowUnixMs() / 1000;
    auto it = std::find_if(tracks_.begin(), tracks_.end(), [&](const BlacklistEntry& e) {
        return (!entry.id.empty() && e.id == entry.id) ||
               (entry.id.empty() && TasteModel::foldKey(e.name) == TasteModel::foldKey(entry.name) &&
                TasteModel::foldKey(e.artist) == TasteModel::foldKey(entry.artist));
    });
    if (it != tracks_.end()) *it = std::move(entry);
    else tracks_.insert(tracks_.begin(), std::move(entry));
    ++revision_;
}

void BlacklistStore::blockArtist(BlacklistEntry entry, int64_t nowUnix) {
    if (entry.id.empty() && entry.name.empty()) return;
    entry.artist.clear();
    if (entry.addedAtUnix <= 0) entry.addedAtUnix = nowUnix > 0 ? nowUnix : nowUnixMs() / 1000;
    auto it = std::find_if(artists_.begin(), artists_.end(), [&](const BlacklistEntry& e) {
        return (!entry.id.empty() && e.id == entry.id) ||
               (!entry.name.empty() && TasteModel::foldKey(e.name) == TasteModel::foldKey(entry.name));
    });
    if (it != artists_.end()) *it = std::move(entry);
    else artists_.insert(artists_.begin(), std::move(entry));
    ++revision_;
}

bool BlacklistStore::removeTrack(std::string_view id, std::string_view name) {
    const auto oldSize = tracks_.size();
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), [&](const BlacklistEntry& e) {
        if (!id.empty() && e.id == id) return true;
        return id.empty() && !name.empty() && TasteModel::foldKey(e.name) == TasteModel::foldKey(name);
    }), tracks_.end());
    if (tracks_.size() != oldSize) { ++revision_; return true; }
    return false;
}

bool BlacklistStore::removeArtist(std::string_view id, std::string_view name) {
    const auto oldSize = artists_.size();
    artists_.erase(std::remove_if(artists_.begin(), artists_.end(), [&](const BlacklistEntry& e) {
        if (!id.empty() && e.id == id) return true;
        return !name.empty() && TasteModel::foldKey(e.name) == TasteModel::foldKey(name);
    }), artists_.end());
    if (artists_.size() != oldSize) { ++revision_; return true; }
    return false;
}

void BlacklistStore::clear() {
    tracks_.clear();
    artists_.clear();
    ++revision_;
}

bool BlacklistStore::load(const std::filesystem::path& file) {
    tracks_.clear();
    artists_.clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        std::error_code ec;
        std::filesystem::copy_file(file, file.wstring() + L".bad",
                                   std::filesystem::copy_options::overwrite_existing, ec);
        return false;
    }
    auto readArr = [](const json& arr, std::vector<BlacklistEntry>& out) {
        if (!arr.is_array()) return;
        for (const auto& j : arr) {
            if (!j.is_object()) continue;
            BlacklistEntry e;
            e.id = j.value("id", std::string());
            e.name = j.value("name", std::string());
            e.artist = j.value("artist", std::string());
            e.durationMs = j.value("durationMs", 0);
            e.addedAtUnix = j.value("addedAt", int64_t{0});
            if (!e.id.empty() || !e.name.empty()) out.push_back(std::move(e));
        }
    };
    if (doc.contains("tracks")) readArr(doc["tracks"], tracks_);
    if (doc.contains("artists")) readArr(doc["artists"], artists_);
    ++revision_;
    return true;
}

bool BlacklistStore::save(const std::filesystem::path& file) const {
    auto writeArr = [](const std::vector<BlacklistEntry>& list) {
        json arr = json::array();
        for (const auto& e : list) {
            arr.push_back({{"id", e.id}, {"name", e.name}, {"artist", e.artist},
                           {"durationMs", e.durationMs}, {"addedAt", e.addedAtUnix}});
        }
        return arr;
    };
    json doc{{"version", 1}, {"tracks", writeArr(tracks_)}, {"artists", writeArr(artists_)}};
    return atomicWriteFile(file, doc.dump(2));
}

} // namespace ot::core
