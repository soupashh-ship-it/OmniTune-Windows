#pragma once

#include "audio/AutoEq.h"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ot::audio {

struct AutoEqProfileResult {
    std::string deviceId;
    std::string path;
    std::string error;
    std::optional<PeqProfile> profile;
};

struct AutoEqWorkerSnapshot {
    std::string query;
    std::vector<AutoEqEntry> entries;
    bool searching = false;
    bool loadingProfile = false;
    std::string error;
};

// Serializes catalog refresh/search and profile downloads away from the Win32 UI thread.
class AutoEqWorker {
public:
    explicit AutoEqWorker(AutoEqCatalog& catalog);
    ~AutoEqWorker();
    AutoEqWorker(const AutoEqWorker&) = delete;
    AutoEqWorker& operator=(const AutoEqWorker&) = delete;

    void setQuery(std::string query);
    void requestProfile(std::string path, std::string deviceId);
    AutoEqWorkerSnapshot snapshot() const;
    std::optional<AutoEqProfileResult> takeProfileResult();

private:
    struct SearchTask {
        uint64_t generation = 0;
        std::string query;
    };
    struct ProfileTask {
        AutoEqEntry entry;
        std::string deviceId;
    };

    void run();

    AutoEqCatalog& _catalog;
    mutable std::mutex _mutex;
    std::condition_variable _wake;
    std::optional<SearchTask> _pendingSearch;
    std::optional<ProfileTask> _pendingProfile;
    std::optional<AutoEqProfileResult> _profileResult;
    std::vector<AutoEqEntry> _entries;
    std::string _query;
    std::string _error;
    uint64_t _generation = 0;
    bool _searching = false;
    bool _loadingProfile = false;
    bool _stopping = false;
    std::thread _thread;
};

} // namespace ot::audio
