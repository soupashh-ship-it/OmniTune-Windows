// Persistent podcast subscriptions, episode progress and download paths use podcasts/podcasts.json from v0.2.1.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

class PodcastStore {
public:
    // Reads podcasts.json, falling back to the legacy sibling subscriptions.json list when needed.
    // Corrupt state is backed up and replaced by an empty, writable store, matching SafeStorage recovery.
    bool load(const fs::path& file);
    bool save() const;
    bool ready() const { return _ready; }
    bool damaged() const { return _damaged; }

    const std::vector<nlohmann::json>& subscriptions() const { return _subscriptions; }
    const nlohmann::json* findByFeedUrl(std::string_view feedUrl) const;
    bool subscribe(nlohmann::json show);
    bool upsert(nlohmann::json show);
    bool unsubscribe(std::string_view feedUrl);

    std::pair<int64_t, bool> progress(std::string_view episodeId) const;
    static bool isPlayedAt(int64_t positionMs, int64_t durationMs);
    bool updateProgress(std::string_view episodeId, int64_t positionMs, int64_t durationMs);
    int64_t totalSavedTimeMs() const;
    bool addSavedTime(std::string_view feedUrl, int64_t deltaMs);

    std::optional<fs::path> downloadedFile(std::string_view episodeId) const;
    bool setDownloadedFile(std::string_view episodeId, fs::path file);
    // Clears only persisted references; the caller decides whether the file itself is safe to delete.
    bool clearDownloadedFile(std::string_view episodeId);

private:
    nlohmann::json _document = nlohmann::json::object();
    std::vector<nlohmann::json> _subscriptions;
    fs::path _file;
    bool _ready = false;
    bool _damaged = false;

    bool saveDocument() const;
    void hydrateEpisodes();
};

} // namespace ot::core
