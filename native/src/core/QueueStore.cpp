#include "core/QueueStore.h"

#include "core/Log.h"
#include "core/Util.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace ot::core {

namespace {

const nlohmann::json* findCI(const nlohmann::json& obj, std::string_view lowerKey) {
    if (!obj.is_object()) return nullptr;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        std::string k = it.key();
        for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (k == lowerKey) return &it.value();
    }
    return nullptr;
}

std::string strCI(const nlohmann::json& obj, std::string_view lowerKey) {
    if (const auto* v = findCI(obj, lowerKey); v && v->is_string()) return v->get<std::string>();
    return {};
}

QueueItem parseItem(const nlohmann::json& j) {
    QueueItem item;
    if (!j.is_object()) return item;
    item.extra = j;
    item.id = strCI(j, "id");
    item.videoId = strCI(j, "videoid");
    item.name = strCI(j, "name");
    item.localPath = strCI(j, "localpath");
    item.addedBy = strCI(j, "addedby");
    item.camelotKey = strCI(j, "camelotkey");
    item.musicalKey = strCI(j, "musicalkey");
    if (const auto* d = findCI(j, "durationms"); d && d->is_number_integer()) item.durationMs = d->get<int>();
    if (const auto* b = findCI(j, "bpm"); b && b->is_number()) item.bpm = b->get<double>();
    if (const auto* artists = findCI(j, "artists"); artists && artists->is_array()) {
        for (const auto& a : *artists) {
            const std::string n = strCI(a, "name");
            if (!n.empty()) {
                if (!item.artist.empty()) item.artist += ", ";
                item.artist += n;
            }
        }
    }
    if (item.artist.empty()) item.artist = strCI(j, "artist");
    if (const auto* album = findCI(j, "album"); album && album->is_object()) {
        item.album = strCI(*album, "name");
        if (const auto* imgs = findCI(*album, "images"); imgs && imgs->is_array() && !imgs->empty()) {
            item.coverUrl = strCI(imgs->front(), "url");
        }
    }
    if (item.coverUrl.empty()) item.coverUrl = strCI(j, "coverurl");
    return item;
}

nlohmann::json serializeItem(const QueueItem& item) {
    nlohmann::json j = item.extra.is_object() ? item.extra : nlohmann::json::object();
    j["id"] = item.id;
    j["videoId"] = item.videoId;
    j["name"] = item.name;
    j["localPath"] = item.localPath;
    j["durationMs"] = item.durationMs;
    if (!item.addedBy.empty()) j["addedBy"] = item.addedBy;
    if (item.bpm > 0.0) j["bpm"] = item.bpm;
    if (!item.camelotKey.empty()) j["camelotKey"] = item.camelotKey;
    if (!item.musicalKey.empty()) j["musicalKey"] = item.musicalKey;
    if (!item.artist.empty() && (!j.contains("artists") || !j["artists"].is_array())) {
        j["artists"] = nlohmann::json::array({{{"name", item.artist}}});
    }
    if (!item.album.empty() || !item.coverUrl.empty()) {
        if (!j.contains("album") || !j["album"].is_object()) j["album"] = nlohmann::json::object();
        if (!item.album.empty()) j["album"]["name"] = item.album;
        if (!item.coverUrl.empty() && (!j["album"].contains("images") || !j["album"]["images"].is_array())) {
            j["album"]["images"] = nlohmann::json::array({{{"url", item.coverUrl}}});
        }
    }
    return j;
}

} // namespace

void QueueStore::ensureDefaultQueue() {
    if (_queues.empty()) {
        NamedQueue q;
        q.id = "q1";
        q.name = "Queue 1";
        _queues.push_back(std::move(q));
    }
    _activeIndex = std::clamp(_activeIndex, 0, static_cast<int>(_queues.size()) - 1);
}

void QueueStore::rebuildIdentityOrder(NamedQueue& q) {
    if (q.order.size() == q.items.size()) return;
    q.order.clear();
    q.order.reserve(q.items.size());
    for (int i = 0; i < static_cast<int>(q.items.size()); ++i) q.order.push_back(i);
    if (q.items.empty()) q.currentOrderIndex = -1;
    else if (q.currentOrderIndex >= static_cast<int>(q.items.size())) q.currentOrderIndex = 0;
}

bool QueueStore::load(const fs::path& file) {
    _queues.clear();
    _activeIndex = 0;
    const auto text = readFileUtf8(file);
    if (!text) {
        ensureDefaultQueue();
        return true;
    }
    const auto doc = nlohmann::json::parse(*text, nullptr, false);
    if (!doc.is_array()) {
        Log::warn("QueueStore", "corrupt queues JSON; backed up and recovered default queue");
        backupCorrupt(file);
        ensureDefaultQueue();
        return false;
    }
    for (const auto& qj : doc) {
        if (!qj.is_object()) continue;
        NamedQueue q;
        q.id = strCI(qj, "id");
        if (q.id.empty()) q.id = "q" + std::to_string(_queues.size() + 1);
        q.name = strCI(qj, "name");
        if (q.name.empty()) q.name = "Queue " + std::to_string(_queues.size() + 1);
        if (const auto* items = findCI(qj, "items"); items && items->is_array()) {
            for (const auto& it : *items) {
                QueueItem parsed = parseItem(it);
                if (!parsed.id.empty() || !parsed.name.empty()) q.items.push_back(std::move(parsed));
            }
        }
        if (const auto* ord = findCI(qj, "order"); ord && ord->is_array()) {
            std::unordered_set<int> seen;
            for (const auto& idx : *ord) {
                if (idx.is_number_integer()) {
                    const int i = idx.get<int>();
                    if (i >= 0 && i < static_cast<int>(q.items.size()) && seen.insert(i).second) q.order.push_back(i);
                }
            }
        }
        if (const auto* ci = findCI(qj, "currentorderindex"); ci && ci->is_number_integer())
            q.currentOrderIndex = ci->get<int>();
        if (const auto* pos = findCI(qj, "positionms"); pos && pos->is_number_integer())
            q.positionMs = pos->get<int64_t>();
        if (const auto* sh = findCI(qj, "shuffle"); sh && sh->is_boolean()) q.shuffle = sh->get<bool>();
        if (const auto rep = strCI(qj, "repeat"); !rep.empty()) q.repeat = rep;
        if (const auto* ctx = findCI(qj, "context"); ctx && ctx->is_object()) q.context = *ctx;
        rebuildIdentityOrder(q);
        _queues.push_back(std::move(q));
    }
    ensureDefaultQueue();
    return true;
}

bool QueueStore::save(const fs::path& file) const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& q : _queues) {
        nlohmann::json items = nlohmann::json::array();
        for (const auto& it : q.items) items.push_back(serializeItem(it));
        arr.push_back({
            {"id", q.id},
            {"name", q.name},
            {"items", std::move(items)},
            {"order", q.order},
            {"currentOrderIndex", q.currentOrderIndex},
            {"positionMs", q.positionMs},
            {"shuffle", q.shuffle},
            {"repeat", q.repeat},
            {"context", q.context.is_object() ? q.context : nlohmann::json::object()},
        });
    }
    return writeFileUtf8(file, arr.dump(2), /*withBom=*/true);
}

NamedQueue& QueueStore::activeQueue() {
    ensureDefaultQueue();
    return _queues[static_cast<size_t>(_activeIndex)];
}

const NamedQueue& QueueStore::activeQueue() const {
    return _queues[static_cast<size_t>(_activeIndex)];
}

int QueueStore::createQueue(std::string name) {
    ensureDefaultQueue();
    NamedQueue q;
    q.id = "q" + std::to_string(_queues.size() + 1) + "_" + std::to_string(nowUnixSeconds() % 10000);
    q.name = name.empty() ? ("Queue " + std::to_string(_queues.size() + 1)) : std::move(name);
    _queues.push_back(std::move(q));
    _activeIndex = static_cast<int>(_queues.size()) - 1;
    return _activeIndex;
}

int QueueStore::moveUpcomingToNewQueue(std::string name) {
    ensureDefaultQueue();
    const auto upcoming = upcomingItems();
    if (upcoming.empty()) return -1;
    clearUpcoming();
    const int newIdx = createQueue(std::move(name));
    NamedQueue& dst = _queues[static_cast<size_t>(newIdx)];
    dst.items = upcoming;
    rebuildIdentityOrder(dst);
    dst.currentOrderIndex = dst.order.empty() ? -1 : 0;
    return newIdx;
}

bool QueueStore::renameQueue(int index, std::string name) {
    if (index < 0 || index >= static_cast<int>(_queues.size()) || name.empty()) return false;
    _queues[static_cast<size_t>(index)].name = std::move(name);
    return true;
}

bool QueueStore::deleteQueue(int index) {
    if (_queues.size() <= 1 || index < 0 || index >= static_cast<int>(_queues.size())) return false;
    _queues.erase(_queues.begin() + index);
    _activeIndex = std::clamp(_activeIndex, 0, static_cast<int>(_queues.size()) - 1);
    return true;
}

bool QueueStore::switchQueue(int index) {
    if (index < 0 || index >= static_cast<int>(_queues.size())) return false;
    _activeIndex = index;
    return true;
}

void QueueStore::enqueue(QueueItem item) {
    NamedQueue& q = activeQueue();
    const int idx = static_cast<int>(q.items.size());
    q.items.push_back(std::move(item));
    q.order.push_back(idx);
    if (q.currentOrderIndex < 0 && !q.order.empty()) q.currentOrderIndex = 0;
}

void QueueStore::playNext(QueueItem item) {
    NamedQueue& q = activeQueue();
    const int idx = static_cast<int>(q.items.size());
    q.items.push_back(std::move(item));
    const int insertPos = (q.currentOrderIndex >= 0 && q.currentOrderIndex < static_cast<int>(q.order.size()))
                              ? (q.currentOrderIndex + 1)
                              : 0;
    q.order.insert(q.order.begin() + insertPos, idx);
    if (q.currentOrderIndex < 0) q.currentOrderIndex = 0;
}

bool QueueStore::removeAtOrder(int orderIdx) {
    NamedQueue& q = activeQueue();
    if (orderIdx < 0 || orderIdx >= static_cast<int>(q.order.size())) return false;
    const int itemIdx = q.order[static_cast<size_t>(orderIdx)];
    q.order.erase(q.order.begin() + orderIdx);
    q.items.erase(q.items.begin() + itemIdx);
    for (int& o : q.order) {
        if (o > itemIdx) --o;
    }
    if (q.order.empty()) q.currentOrderIndex = -1;
    else if (orderIdx < q.currentOrderIndex) --q.currentOrderIndex;
    else if (q.currentOrderIndex >= static_cast<int>(q.order.size()))
        q.currentOrderIndex = static_cast<int>(q.order.size()) - 1;
    return true;
}

bool QueueStore::moveOrderItem(int fromOrderIdx, int toOrderIdx) {
    NamedQueue& q = activeQueue();
    if (fromOrderIdx < 0 || fromOrderIdx >= static_cast<int>(q.order.size()) || toOrderIdx < 0 ||
        toOrderIdx >= static_cast<int>(q.order.size()) || fromOrderIdx == toOrderIdx)
        return false;
    const int val = q.order[static_cast<size_t>(fromOrderIdx)];
    q.order.erase(q.order.begin() + fromOrderIdx);
    q.order.insert(q.order.begin() + toOrderIdx, val);
    if (q.currentOrderIndex == fromOrderIdx) q.currentOrderIndex = toOrderIdx;
    else if (fromOrderIdx < q.currentOrderIndex && toOrderIdx >= q.currentOrderIndex) --q.currentOrderIndex;
    else if (fromOrderIdx > q.currentOrderIndex && toOrderIdx <= q.currentOrderIndex) ++q.currentOrderIndex;
    return true;
}

void QueueStore::clearUpcoming() {
    NamedQueue& q = activeQueue();
    if (q.currentOrderIndex < 0 || q.order.empty()) {
        q.items.clear();
        q.order.clear();
        q.currentOrderIndex = -1;
        return;
    }
    const size_t keepEnd = static_cast<size_t>(std::min(q.currentOrderIndex + 1, static_cast<int>(q.order.size())));
    std::vector<QueueItem> keptItems;
    std::vector<int> keptOrder;
    for (size_t oi = 0; oi < keepEnd; ++oi) {
        keptOrder.push_back(static_cast<int>(keptItems.size()));
        keptItems.push_back(std::move(q.items[static_cast<size_t>(q.order[oi])]));
    }
    q.items = std::move(keptItems);
    q.order = std::move(keptOrder);
}

std::vector<QueueItem> QueueStore::upcomingItems() const {
    const NamedQueue& q = activeQueue();
    std::vector<QueueItem> out;
    const int start = std::max(0, q.currentOrderIndex + 1);
    for (int oi = start; oi < static_cast<int>(q.order.size()); ++oi) {
        const int idx = q.order[static_cast<size_t>(oi)];
        if (idx >= 0 && idx < static_cast<int>(q.items.size())) out.push_back(q.items[static_cast<size_t>(idx)]);
    }
    return out;
}

void QueueStore::replaceUpcoming(std::vector<QueueItem> items) {
    clearUpcoming();
    for (auto& it : items) enqueue(std::move(it));
}

} // namespace ot::core
