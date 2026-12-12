#include "core/LikedTracksStore.h"

#include "core/Util.h"

#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <algorithm>
#include <climits>
#include <vector>

namespace ot::core {

namespace {

std::string textField(const nlohmann::json& value, const char* key) {
    const auto found = value.find(key);
    return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}

std::string artistLine(const nlohmann::json& value) {
    const auto artists = value.find("artists");
    if (artists != value.end() && artists->is_array()) {
        std::string result;
        for (const auto& artist : *artists) {
            const std::string name = textField(artist, "name");
            if (name.empty()) continue;
            if (!result.empty()) result += ", ";
            result += name;
        }
        if (!result.empty()) return result;
    }
    return "Unknown Artist";
}

std::string identity(const LikedTrack& track) {
    return track.id.empty() ? (track.artist.empty() ? "Unknown Artist" : track.artist) + ":" + track.title
                            : track.id;
}

bool matches(const nlohmann::json& value, const LikedTrack& track) {
    if (!value.is_object()) return false;
    const std::string id = textField(value, "id");
    if (!track.id.empty()) return id == track.id;
    return id.empty() && artistLine(value) + ":" + textField(value, "name") == identity(track);
}

int64_t integerField(const nlohmann::json& value, const char* key) {
    const auto found = value.find(key);
    return found != value.end() && found->is_number_integer() ? found->get<int64_t>() : 0;
}

LikedTrack fromTrackJson(const nlohmann::json& value) {
    LikedTrack track;
    if (!value.is_object()) return track;
    track.id = textField(value, "id");
    track.videoId = textField(value, "videoId");
    track.title = textField(value, "name");
    track.artist = artistLine(value);
    track.durationMs = integerField(value, "durationMs");
    track.addedAtUnix = integerField(value, "addedAt");
    if (const auto album = value.find("album"); album != value.end() && album->is_object())
        track.album = textField(*album, "name");
    if (const auto path = value.find("localPath"); path != value.end() && path->is_string())
        track.localPath = path->get<std::string>();
    return track;
}

nlohmann::json toTrackJson(const LikedTrack& track) {
    const std::string artist = track.artist.empty() ? "Unknown Artist" : track.artist;
    return {
        {"id", track.id}, {"videoId", track.videoId}, {"name", track.title},
        {"artists", nlohmann::json::array({{{"id", ""}, {"name", artist}}})},
        {"album", {{"id", ""}, {"name", track.album.empty() ? "Local Files" : track.album},
                   {"images", nlohmann::json::array()}}},
        {"durationMs", track.durationMs}, {"explicitContent", false}, {"playable", true},
        {"addedAt", track.addedAtUnix}, {"trackNumber", 0}, {"discNumber", 0}, {"year", 0},
        {"albumArtist", ""}, {"listenCount", 0}, {"uid", ""}, {"recommended", false}, {"queued", false},
        {"localPath", track.localPath.empty() ? nlohmann::json(nullptr) : nlohmann::json(track.localPath)},
        {"bpm", nullptr}, {"musicalKey", nullptr}, {"camelotKey", nullptr}, {"energy", nullptr},
        {"replayGainDb", nullptr}, {"replayGainPeak", nullptr}, {"genres", nlohmann::json::array()},
        {"isAiArtist", false}, {"isPodcast", false}, {"isRadio", false}, {"podcastFeedUrl", nullptr},
        {"streamUrl", nullptr}, {"addedBy", ""}
    };
}

} // namespace

bool LikedTracksStore::load(const fs::path& file) {
    _records.clear();
    _ready = false;
    const auto contents = readFileUtf8(file);
    if (!contents) {
        std::error_code ec;
        if (!fs::exists(file, ec) && !ec) {
            _ready = true;
            return true;
        }
        return false;
    }

    const nlohmann::json parsed = nlohmann::json::parse(*contents, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_array()) return false;
    _records.reserve(parsed.size());
    for (const auto& item : parsed) _records.push_back(item);
    _ready = true;
    return true;
}

bool LikedTracksStore::save(const fs::path& file) const {
    if (!_ready) return false;
    nlohmann::json array = nlohmann::json::array();
    for (const auto& record : _records) array.push_back(record);
    return writeFileUtf8(file, array.dump(2), true);
}

bool LikedTracksStore::isLiked(const LikedTrack& track) const {
    return std::any_of(_records.begin(), _records.end(), [&](const auto& record) { return matches(record, track); });
}

std::vector<LikedTrack> LikedTracksStore::tracks() const {
    std::vector<LikedTrack> result;
    result.reserve(_records.size());
    for (const auto& record : _records) {
        if (record.is_object()) result.push_back(fromTrackJson(record));
    }
    return result;
}

bool LikedTracksStore::toggle(LikedTrack track) {
    if (!_ready) return false;
    const auto existing = std::find_if(_records.begin(), _records.end(),
                                       [&](const auto& record) { return matches(record, track); });
    if (existing != _records.end()) {
        _records.erase(existing);
        return false;
    }
    if (track.addedAtUnix <= 0) track.addedAtUnix = nowUnixSeconds();
    _records.insert(_records.begin(), toTrackJson(track));
    return true;
}

std::string localTrackId(const fs::path& path) {
    std::error_code ec;
    const fs::path absolute = fs::absolute(path, ec);
    const std::wstring source = (ec ? path : absolute).wstring();
    if (source.empty() || source.size() >= static_cast<std::size_t>(INT_MAX)) return {};

    const int required = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, source.c_str(), -1,
                                         nullptr, 0, nullptr, nullptr, 0);
    if (required <= 1) return {};
    std::wstring lowercase(static_cast<std::size_t>(required), L'\0');
    if (::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, source.c_str(), -1, lowercase.data(), required,
                        nullptr, nullptr, 0) != required)
        return {};
    lowercase.resize(static_cast<std::size_t>(required - 1));

    const std::string utf8 = toUtf8(lowercase);
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    DWORD objectLength = 0;
    DWORD returned = 0;
    NTSTATUS status = ::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectLength),
                                          sizeof(objectLength), &returned, 0);
    if (status < 0 || objectLength == 0) {
        ::BCryptCloseAlgorithmProvider(algorithm, 0);
        return {};
    }
    std::vector<UCHAR> object(objectLength);
    std::array<UCHAR, 32> digest{};
    BCRYPT_HASH_HANDLE hash = nullptr;
    status = ::BCryptCreateHash(algorithm, &hash, object.data(), objectLength, nullptr, 0, 0);
    if (status >= 0) status = ::BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(utf8.data())),
                                               static_cast<ULONG>(utf8.size()), 0);
    if (status >= 0) status = ::BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
    if (hash) ::BCryptDestroyHash(hash);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return {};

    static constexpr char hex[] = "0123456789abcdef";
    std::string id = "local:";
    id.reserve(22);
    for (std::size_t i = 0; i < 8; ++i) {
        id.push_back(hex[digest[i] >> 4]);
        id.push_back(hex[digest[i] & 0x0f]);
    }
    return id;
}

} // namespace ot::core
