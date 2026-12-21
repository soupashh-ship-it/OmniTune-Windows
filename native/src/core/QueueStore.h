#pragma once
// v0.2.1 NamedQueue multi-queue persistence (queues.json) preserving track DTO metadata and cloud non-local
// invariants (isLocallyPlayable() requires a verified localPath).

#include <cstdint>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

struct QueueItem {
    std::string id;
    std::string videoId;
    std::string name;
    std::string artist;
    std::string album;
    std::string localPath;
    std::string coverUrl;
    std::string addedBy;
    int durationMs = 0;
    double bpm = 0.0;
    std::string camelotKey;
    std::string musicalKey;
    nlohmann::json extra = nlohmann::json::object();

    bool isLocallyPlayable() const { return !localPath.empty(); }
};

struct NamedQueue {
    std::string id;
    std::string name = "Queue 1";
    std::vector<QueueItem> items;
    std::vector<int> order;
    int currentOrderIndex = -1;
    int64_t positionMs = 0;
    bool shuffle = false;
    std::string repeat = "Off";
    nlohmann::json context = nlohmann::json::object();
};

class QueueStore {
public:
    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;

    NamedQueue& activeQueue();
    const NamedQueue& activeQueue() const;
    int activeIndex() const { return _activeIndex; }
    std::vector<NamedQueue>& queues() { return _queues; }
    const std::vector<NamedQueue>& queues() const { return _queues; }

    int createQueue(std::string name);
    int moveUpcomingToNewQueue(std::string name);
    bool renameQueue(int index, std::string name);
    bool deleteQueue(int index);
    bool switchQueue(int index);

    void enqueue(QueueItem item);
    void playNext(QueueItem item);
    bool removeAtOrder(int orderIdx);
    bool moveOrderItem(int fromOrderIdx, int toOrderIdx);
    void clearUpcoming();
    std::vector<QueueItem> upcomingItems() const;
    void replaceUpcoming(std::vector<QueueItem> items);

private:
    void ensureDefaultQueue();
    void rebuildIdentityOrder(NamedQueue& q);

    std::vector<NamedQueue> _queues;
    int _activeIndex = 0;
};

} // namespace ot::core
