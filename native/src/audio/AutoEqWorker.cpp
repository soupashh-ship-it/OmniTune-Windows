#include "audio/AutoEqWorker.h"

#include <algorithm>
#include <utility>

namespace ot::audio {

AutoEqWorker::AutoEqWorker(AutoEqCatalog& catalog) : _catalog(catalog), _thread([this] { run(); }) {}

AutoEqWorker::~AutoEqWorker() {
    {
        std::lock_guard lock(_mutex);
        _stopping = true;
    }
    _wake.notify_all();
    if (_thread.joinable()) _thread.join();
}

void AutoEqWorker::setQuery(std::string query) {
    {
        std::lock_guard lock(_mutex);
        if (query == _query && (_searching || _error.empty() || query.size() < 2)) return;
        _query = std::move(query);
        ++_generation;
        _entries.clear();
        _error.clear();
        _searching = _query.size() >= 2;
        _pendingSearch.reset();
        if (_searching) _pendingSearch = SearchTask{_generation, _query};
    }
    _wake.notify_one();
}

void AutoEqWorker::requestProfile(std::string path, std::string deviceId) {
    {
        std::lock_guard lock(_mutex);
        _pendingProfile.reset();
        _profileResult.reset();
        _error.clear();
        const auto found = std::find_if(_entries.begin(), _entries.end(), [&](const AutoEqEntry& entry) {
            return entry.path == path;
        });
        if (found == _entries.end()) {
            _loadingProfile = false;
            _profileResult = AutoEqProfileResult{std::move(deviceId), std::move(path),
                                                 "The AutoEq search result is no longer available", std::nullopt};
        } else {
            _pendingProfile = ProfileTask{*found, std::move(deviceId)};
            _loadingProfile = true;
        }
    }
    _wake.notify_one();
}

AutoEqWorkerSnapshot AutoEqWorker::snapshot() const {
    std::lock_guard lock(_mutex);
    return {_query, _entries, _searching, _loadingProfile, _error};
}

std::optional<AutoEqProfileResult> AutoEqWorker::takeProfileResult() {
    std::lock_guard lock(_mutex);
    auto result = std::move(_profileResult);
    _profileResult.reset();
    return result;
}

void AutoEqWorker::run() {
    for (;;) {
        std::optional<ProfileTask> profileTask;
        std::optional<SearchTask> searchTask;
        {
            std::unique_lock lock(_mutex);
            _wake.wait(lock, [&] { return _stopping || _pendingProfile || _pendingSearch; });
            if (_stopping) return;
            if (_pendingProfile) {
                profileTask = std::move(_pendingProfile);
                _pendingProfile.reset();
            } else if (_pendingSearch) {
                searchTask = std::move(_pendingSearch);
                _pendingSearch.reset();
            }
        }

        if (profileTask) {
            AutoEqProfileResult result;
            result.deviceId = std::move(profileTask->deviceId);
            result.path = profileTask->entry.path;
            result.profile = _catalog.downloadProfile(profileTask->entry, &result.error);
            if (result.profile) result.profile->enabled = true;
            {
                std::lock_guard lock(_mutex);
                _loadingProfile = false;
                _error = result.error;
                _profileResult = std::move(result);
            }
            continue;
        }

        if (searchTask) {
            std::vector<AutoEqEntry> entries;
            std::string error;
            if (!_catalog.ensureCatalog(false, &error)) {
                entries.clear();
            } else {
                entries = _catalog.search(searchTask->query, 8);
            }
            std::lock_guard lock(_mutex);
            if (searchTask->generation != _generation) continue;
            _entries = std::move(entries);
            _searching = false;
            _error = std::move(error);
        }
    }
}

} // namespace ot::audio
