#include "core/PodcastStore.h"

#include "core/Util.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <string>
#include <system_error>

namespace ot::core {
namespace {

using Json = nlohmann::json;

bool equalInsensitive(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        const auto a = static_cast<unsigned char>(left[index]);
        const auto b = static_cast<unsigned char>(right[index]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

template <typename Object>
auto findProperty(Object& object, std::string_view key) {
    if (!object.is_object()) return object.end();
    for (auto it = object.begin(); it != object.end(); ++it)
        if (equalInsensitive(it.key(), key)) return it;
    return object.end();
}

const Json* field(const Json& object, std::string_view key) {
    if (!object.is_object()) return nullptr;
    const auto found = findProperty(object, key);
    return found == object.end() ? nullptr : &found.value();
}

Json* mutableField(Json& object, std::string_view key) {
    if (!object.is_object()) return nullptr;
    const auto found = findProperty(object, key);
    return found == object.end() ? nullptr : &found.value();
}

void setField(Json& object, std::string_view key, Json value) {
    if (!object.is_object()) object = Json::object();
    const auto found = findProperty(object, key);
    if (found != object.end()) object.erase(found);
    object[std::string(key)] = std::move(value);
}

int64_t integer(const Json* value, int64_t fallback = 0) {
    if (!value || !value->is_number()) return fallback;
    try {
        if (value->is_number_unsigned()) {
            const uint64_t number = value->get<uint64_t>();
            return number > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())
                       ? (std::numeric_limits<int64_t>::max)()
                       : static_cast<int64_t>(number);
        }
        return value->get<int64_t>();
    } catch (...) {
        return fallback;
    }
}

std::string string(const Json* value) {
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}

std::string pathUtf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

fs::path pathFromUtf8(std::string_view value) {
    std::u8string encoded;
    encoded.reserve(value.size());
    for (const unsigned char byte : value) encoded.push_back(static_cast<char8_t>(byte));
    return fs::path(encoded);
}

std::pair<int64_t, bool> readProgress(const Json* value) {
    if (!value) return {0, false};
    if (value->is_array() && value->size() >= 2) {
        const bool completed = (*value)[1].is_boolean() && (*value)[1].get<bool>();
        return {integer(&(*value)[0]), completed};
    }
    if (!value->is_object()) return {0, false};
    const Json* position = field(*value, "posMs");
    if (!position) position = field(*value, "item1");
    const Json* completed = field(*value, "completed");
    if (!completed) completed = field(*value, "item2");
    return {integer(position), completed && completed->is_boolean() && completed->get<bool>()};
}

Json* mutableShow(std::vector<Json>& shows, std::string_view feedUrl) {
    const auto found = std::find_if(shows.begin(), shows.end(), [feedUrl](const Json& show) {
        return string(field(show, "feedUrl")) == feedUrl;
    });
    return found == shows.end() ? nullptr : &*found;
}

const Json* showByFeedUrl(const std::vector<Json>& shows, std::string_view feedUrl) {
    const auto found = std::find_if(shows.begin(), shows.end(), [feedUrl](const Json& show) {
        return string(field(show, "feedUrl")) == feedUrl;
    });
    return found == shows.end() ? nullptr : &*found;
}

} // namespace

bool PodcastStore::load(const fs::path& file) {
    _file = file;
    _document = {{"subscriptions", Json::array()}, {"progress", Json::object()},
                 {"downloadedFiles", Json::object()}, {"totalSavedTimeMs", 0}};
    _subscriptions.clear();
    _ready = false;
    _damaged = false;

    const auto contents = readFileUtf8(file);
    if (!contents) {
        std::error_code ec;
        const bool exists = fs::exists(file, ec);
        if (ec) return false;
        if (exists) {
            _damaged = true;
            backupCorrupt(file);
            _document = {{"subscriptions", Json::array()}, {"progress", Json::object()},
                         {"downloadedFiles", Json::object()}, {"totalSavedTimeMs", 0}};
        } else {
            const fs::path legacy = file.parent_path() / L"subscriptions.json";
            const auto legacyContents = readFileUtf8(legacy);
            if (legacyContents) {
                Json shows = Json::parse(*legacyContents, nullptr, false);
                if (!shows.is_discarded() && shows.is_array() &&
                    std::all_of(shows.begin(), shows.end(), [](const Json& show) { return show.is_object(); })) {
                    _document = {{"subscriptions", std::move(shows)}, {"progress", Json::object()},
                                 {"downloadedFiles", Json::object()}, {"totalSavedTimeMs", 0}};
                } else {
                    _damaged = true;
                    backupCorrupt(legacy);
                }
            }
        }
        const Json* shows = field(_document, "subscriptions");
        if (shows && shows->is_array()) _subscriptions.assign(shows->begin(), shows->end());
        if (!std::all_of(_subscriptions.begin(), _subscriptions.end(), [](const Json& show) {
                return show.is_object();
            })) {
            _damaged = true;
            _subscriptions.clear();
            setField(_document, "subscriptions", Json::array());
        }
        _ready = true;
        hydrateEpisodes();
        return true;
    }

    Json parsed = Json::parse(*contents, nullptr, false);
    if (parsed.is_discarded()) {
        _damaged = true;
        backupCorrupt(file);
        _document = {{"subscriptions", Json::array()}, {"progress", Json::object()},
                     {"downloadedFiles", Json::object()}, {"totalSavedTimeMs", 0}};
        _ready = true;
        return true;
    }

    if (parsed.is_array()) {
        // The original service read podcasts/subscriptions.json as a bare list before the state DTO existed.
        _document = {{"subscriptions", std::move(parsed)}, {"progress", Json::object()},
                     {"downloadedFiles", Json::object()}, {"totalSavedTimeMs", 0}};
    } else if (parsed.is_object()) {
        _document = std::move(parsed);
    } else {
        _damaged = true;
        backupCorrupt(file);
        _document = Json::object();
    }

    Json* subscriptions = nullptr;
    auto subscriptionField = findProperty(_document, "subscriptions");
    if (subscriptionField != _document.end()) {
        if (!subscriptionField->is_array()) {
            _damaged = true;
            backupCorrupt(file);
            _document = Json::object();
            subscriptionField = _document.end();
        } else {
            subscriptions = &subscriptionField.value();
        }
    }
    if (!subscriptions) {
        _document["subscriptions"] = Json::array();
        subscriptions = &_document["subscriptions"];
    }

    auto progressField = findProperty(_document, "progress");
    if (progressField == _document.end() || !progressField->is_object()) {
        if (progressField != _document.end()) _damaged = true;
        if (_damaged) backupCorrupt(file);
        setField(_document, "progress", Json::object());
    }
    auto downloadsField = findProperty(_document, "downloadedFiles");
    if (downloadsField == _document.end() || !downloadsField->is_object()) {
        if (downloadsField != _document.end()) _damaged = true;
        if (_damaged) backupCorrupt(file);
        setField(_document, "downloadedFiles", Json::object());
    }
    const Json* savedTime = field(_document, "totalSavedTimeMs");
    if (!savedTime || !savedTime->is_number()) {
        if (savedTime) _damaged = true;
        setField(_document, "totalSavedTimeMs", 0);
    }

    _subscriptions.assign(subscriptions->begin(), subscriptions->end());
    if (!std::all_of(_subscriptions.begin(), _subscriptions.end(), [](const Json& show) { return show.is_object(); })) {
        _damaged = true;
        backupCorrupt(file);
        _subscriptions.clear();
        setField(_document, "subscriptions", Json::array());
    }
    _ready = true;
    hydrateEpisodes();
    return true;
}

bool PodcastStore::save() const {
    return saveDocument();
}

bool PodcastStore::saveDocument() const {
    if (!_ready || _file.empty()) return false;
    Json document = _document;
    setField(document, "subscriptions", _subscriptions);
    return writeFileUtf8(_file, document.dump(2), true);
}

const Json* PodcastStore::findByFeedUrl(std::string_view feedUrl) const {
    return showByFeedUrl(_subscriptions, feedUrl);
}

bool PodcastStore::subscribe(Json show) {
    if (!_ready || !show.is_object()) return false;
    const std::string feedUrl = string(field(show, "feedUrl"));
    if (feedUrl.empty() || findByFeedUrl(feedUrl)) return false;
    setField(show, "subscribed", true);
    _subscriptions.push_back(std::move(show));
    if (saveDocument()) return true;
    _subscriptions.pop_back();
    return false;
}

bool PodcastStore::upsert(Json show) {
    if (!_ready || !show.is_object()) return false;
    const std::string feedUrl = string(field(show, "feedUrl"));
    if (feedUrl.empty()) return false;
    Json* existing = mutableShow(_subscriptions, feedUrl);
    if (!existing) {
        _subscriptions.push_back(std::move(show));
        if (saveDocument()) return true;
        _subscriptions.pop_back();
        return false;
    }

    Json previous = *existing;
    for (auto it = show.begin(); it != show.end(); ++it) setField(*existing, it.key(), it.value());
    if (saveDocument()) return true;
    *existing = std::move(previous);
    return false;
}

bool PodcastStore::unsubscribe(std::string_view feedUrl) {
    if (!_ready) return false;
    const auto found = std::find_if(_subscriptions.begin(), _subscriptions.end(), [feedUrl](const Json& show) {
        return string(field(show, "feedUrl")) == feedUrl;
    });
    if (found == _subscriptions.end()) return false;
    const auto previous = _subscriptions;
    std::erase_if(_subscriptions, [feedUrl](const Json& show) {
        return string(field(show, "feedUrl")) == feedUrl;
    });
    if (saveDocument()) return true;
    _subscriptions = previous;
    return false;
}

std::pair<int64_t, bool> PodcastStore::progress(std::string_view episodeId) const {
    const Json* progressMap = field(_document, "progress");
    if (!progressMap || !progressMap->is_object()) return {0, false};
    const auto found = progressMap->find(std::string(episodeId));
    return found == progressMap->end() ? std::pair<int64_t, bool>{0, false} : readProgress(&found.value());
}

bool PodcastStore::isPlayedAt(int64_t positionMs, int64_t durationMs) {
    return durationMs > 0 &&
           (static_cast<double>(positionMs) / static_cast<double>(durationMs) >= 0.95 ||
            static_cast<long double>(durationMs) - static_cast<long double>(positionMs) <= 30'000.0L);
}

bool PodcastStore::updateProgress(std::string_view episodeId, int64_t positionMs, int64_t durationMs) {
    if (!_ready || episodeId.empty()) return false;
    const Json oldDocument = _document;
    const auto oldSubscriptions = _subscriptions;
    const bool completed = isPlayedAt(positionMs, durationMs);
    Json* progressMapValue = mutableField(_document, "progress");
    if (!progressMapValue || !progressMapValue->is_object()) {
        setField(_document, "progress", Json::object());
        progressMapValue = mutableField(_document, "progress");
    }
    Json& progressMap = *progressMapValue;
    progressMap[std::string(episodeId)] = {{"posMs", positionMs}, {"completed", completed}};

    for (Json& show : _subscriptions) {
        if (!show.is_object()) continue;
        Json* episodes = nullptr;
        auto episodeField = findProperty(show, "episodes");
        if (episodeField == show.end() || !episodeField->is_array()) continue;
        episodes = &episodeField.value();
        for (Json& episode : *episodes) {
            if (string(field(episode, "id")) != episodeId) continue;
            setField(episode, "progressMs", positionMs);
            setField(episode, "completed", completed);
        }
    }
    if (saveDocument()) return true;
    _document = oldDocument;
    _subscriptions = oldSubscriptions;
    return false;
}

int64_t PodcastStore::totalSavedTimeMs() const {
    int64_t sum = 0;
    for (const Json& show : _subscriptions) {
        const int64_t value = integer(field(show, "savedTimeMs"));
        if (value > 0 && sum > (std::numeric_limits<int64_t>::max)() - value)
            sum = (std::numeric_limits<int64_t>::max)();
        else
            sum += value;
    }
    return (std::max)(integer(field(_document, "totalSavedTimeMs")), sum);
}

bool PodcastStore::addSavedTime(std::string_view feedUrl, int64_t deltaMs) {
    if (!_ready || deltaMs <= 0) return false;
    const Json oldDocument = _document;
    const auto oldSubscriptions = _subscriptions;
    const int64_t current = integer(field(_document, "totalSavedTimeMs"));
    const int64_t next = current > (std::numeric_limits<int64_t>::max)() - deltaMs
                             ? (std::numeric_limits<int64_t>::max)()
                             : current + deltaMs;
    setField(_document, "totalSavedTimeMs", next);
    if (Json* show = mutableShow(_subscriptions, feedUrl)) {
        const int64_t saved = integer(field(*show, "savedTimeMs"));
        const int64_t showNext = saved > (std::numeric_limits<int64_t>::max)() - deltaMs
                                     ? (std::numeric_limits<int64_t>::max)()
                                     : saved + deltaMs;
        setField(*show, "savedTimeMs", showNext);
    }
    if (saveDocument()) return true;
    _document = oldDocument;
    _subscriptions = oldSubscriptions;
    return false;
}

std::optional<fs::path> PodcastStore::downloadedFile(std::string_view episodeId) const {
    const Json* files = field(_document, "downloadedFiles");
    if (!files || !files->is_object()) return std::nullopt;
    const auto found = files->find(std::string(episodeId));
    if (found == files->end() || !found->is_string()) return std::nullopt;
    const fs::path path = pathFromUtf8(found->get<std::string>());
    std::error_code ec;
    return fs::is_regular_file(path, ec) && !ec ? std::optional<fs::path>(path) : std::nullopt;
}

bool PodcastStore::setDownloadedFile(std::string_view episodeId, fs::path file) {
    if (!_ready || episodeId.empty() || file.empty()) return false;
    const Json oldDocument = _document;
    const auto oldSubscriptions = _subscriptions;
    Json* filesValue = mutableField(_document, "downloadedFiles");
    if (!filesValue || !filesValue->is_object()) {
        setField(_document, "downloadedFiles", Json::object());
        filesValue = mutableField(_document, "downloadedFiles");
    }
    Json& files = *filesValue;
    files[std::string(episodeId)] = pathUtf8(file);
    for (Json& show : _subscriptions) {
        if (!show.is_object()) continue;
        Json* episodes = nullptr;
        auto episodeField = findProperty(show, "episodes");
        if (episodeField == show.end() || !episodeField->is_array()) continue;
        episodes = &episodeField.value();
        for (Json& episode : *episodes) {
            if (string(field(episode, "id")) == episodeId) setField(episode, "localFile", pathUtf8(file));
        }
    }
    if (saveDocument()) return true;
    _document = oldDocument;
    _subscriptions = oldSubscriptions;
    return false;
}

bool PodcastStore::clearDownloadedFile(std::string_view episodeId) {
    if (!_ready || episodeId.empty()) return false;
    const Json oldDocument = _document;
    const auto oldSubscriptions = _subscriptions;
    Json* files = mutableField(_document, "downloadedFiles");
    if (!files || !files->is_object() || files->erase(std::string(episodeId)) == 0) return false;
    for (Json& show : _subscriptions) {
        if (!show.is_object()) continue;
        auto episodeField = findProperty(show, "episodes");
        if (episodeField == show.end() || !episodeField->is_array()) continue;
        for (Json& episode : episodeField.value()) {
            if (string(field(episode, "id")) == episodeId) setField(episode, "localFile", nullptr);
        }
    }
    if (saveDocument()) return true;
    _document = oldDocument;
    _subscriptions = oldSubscriptions;
    return false;
}

void PodcastStore::hydrateEpisodes() {
    const Json* progressMap = field(_document, "progress");
    const Json* downloads = field(_document, "downloadedFiles");
    for (Json& show : _subscriptions) {
        if (!show.is_object()) continue;
        auto episodeField = findProperty(show, "episodes");
        if (episodeField == show.end() || !episodeField->is_array()) continue;
        for (Json& episode : episodeField.value()) {
            const std::string id = string(field(episode, "id"));
            if (id.empty()) continue;
            if (progressMap && progressMap->is_object()) {
                const auto progressEntry = progressMap->find(id);
                if (progressEntry != progressMap->end()) {
                    const auto [position, completed] = readProgress(&progressEntry.value());
                    setField(episode, "progressMs", position);
                    setField(episode, "completed", completed);
                }
            }
            if (downloads && downloads->is_object()) {
                const auto download = downloads->find(id);
                if (download != downloads->end() && download->is_string()) {
                    const fs::path path = pathFromUtf8(download->get<std::string>());
                    std::error_code ec;
                    if (fs::is_regular_file(path, ec) && !ec) setField(episode, "localFile", pathUtf8(path));
                }
            }
        }
    }
}

} // namespace ot::core
