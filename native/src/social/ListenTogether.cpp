#include "social/ListenTogether.h"

#include "core/Http.h"
#include "core/Log.h"
#include "core/Secret.h"
#include "core/Util.h"
#include "social/EnvelopeCrypto.h"
#include "social/JamValidation.h"
#include "social/MqttLite.h"

#include <nlohmann/json.hpp>

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace ot::social {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr const char* kTag = "ListenTogether";
constexpr int64_t kResumeWindowSec = 10 * 60;
constexpr std::size_t kMaxMembers = detail::kMaxMembers;
constexpr std::array<const char*, 3> kBuiltInBrokers = {"broker.emqx.io", "broker.hivemq.com", "test.mosquitto.org"};

std::string trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::string upperAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

bool istartsWith(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

std::string stripScheme(std::string_view s, std::string_view scheme) {
    return istartsWith(s, scheme) ? std::string(s.substr(scheme.size())) : std::string(s);
}

json trackToDto(const ot::catalog::Track& t) {
    json artists = json::array();
    for (const auto& a : t.artists) artists.push_back({{"id", a.id}, {"name", a.name}});
    json images = json::array();
    for (const auto& img : t.album.images) images.push_back({{"url", img.url}, {"width", img.width}, {"height", img.height}});
    return {
        {"id", t.id},
        {"videoId", t.videoId},
        {"name", t.name},
        {"artists", std::move(artists)},
        {"album", {{"id", t.album.id}, {"name", t.album.name}, {"images", std::move(images)}}},
        {"durationMs", t.durationMs},
        {"addedBy", ""},
    };
}

ot::catalog::Track trackFromDto(const json& j) {
    ot::catalog::Track t;
    if (!j.is_object()) return t;
    t.id = j.value("id", std::string{});
    t.videoId = j.value("videoId", std::string{});
    t.name = j.value("name", std::string{});
    t.durationMs = j.value("durationMs", 0);
    if (const auto ar = j.find("artists"); ar != j.end() && ar->is_array()) {
        for (const auto& a : *ar) {
            if (a.is_object()) t.artists.push_back({a.value("id", std::string{}), a.value("name", std::string{})});
        }
    }
    if (const auto al = j.find("album"); al != j.end() && al->is_object()) {
        t.album.id = al->value("id", std::string{});
        t.album.name = al->value("name", std::string{});
        if (const auto im = al->find("images"); im != al->end() && im->is_array()) {
            for (const auto& m : *im) {
                if (m.is_object()) {
                    t.album.images.push_back({m.value("url", std::string{}), m.value("width", 0), m.value("height", 0)});
                }
            }
        }
    }
    return t;
}

std::string loadOrCreateDeviceId(const fs::path& jamFile) {
    if (!jamFile.empty()) {
        std::ifstream in(jamFile, std::ios::binary);
        if (in) {
            const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const json j = json::parse(raw, nullptr, false);
            if (j.is_object() && j.contains("device") && j["device"].is_string() &&
                !j["device"].get<std::string>().empty()) {
                return j["device"].get<std::string>();
            }
        }
    }
    const auto bytes = randomBytes(8);
    if (bytes.size() != 8) return {};
    const std::string id = hexLower(bytes.data(), bytes.size());
    if (!jamFile.empty()) {
        std::error_code ec;
        fs::create_directories(jamFile.parent_path(), ec);
        (void)ot::core::writeFileUtf8(jamFile, json({{"device", id}}).dump(), false);
    }
    return id;
}

} // namespace

bool ListenTogetherService::ReplayWindow::accept(uint64_t seq) {
    if (!any) {
        top = seq;
        bits = 1ULL;
        any = true;
        return true;
    }
    if (seq > top) {
        const uint64_t shift = seq - top;
        bits = shift >= 64 ? 1ULL : ((bits << shift) | 1ULL);
        top = seq;
        return true;
    }
    const uint64_t diff = top - seq;
    if (diff >= 64) return false;
    const uint64_t mask = 1ULL << diff;
    if ((bits & mask) != 0) return false;
    bits |= mask;
    return true;
}

struct ListenTogetherService::Impl {
    JamStoragePaths paths;
    std::string deviceId;
    std::string customName;
    std::string customBroker;

    mutable std::mutex mu;
    std::shared_ptr<MqttClient> client;
    std::vector<uint8_t> roomId;
    std::vector<uint8_t> roomKey;
    std::string topicBase;

    uint64_t seqEpoch = 0;
    uint64_t seqCounter = 0;
    std::unordered_map<std::string, ReplayWindow> replay;
    std::string hostSender;
    std::unordered_set<std::string> bans;
    std::vector<JamMember> members;
    std::optional<EcdhP256Key> guestEcdh;
    std::unordered_map<std::string, std::vector<uint8_t>> guestPubKeys;

    int64_t clockOffsetMs = 0;
    bool hasClockOffset = false;

    bool active = false;
    bool isHost = false;
    bool connected = false;
    std::string activeBroker;
    std::string roomCode;
    std::string inviteLink;
    std::string hostName;
    bool guestsCanControl = true;
    std::string syncStatusText;
    bool syncAligned = true;
    std::string mediaKind = "music";
    float playbackSpeed = 1.0f;
    std::string matchVideoId;

    std::atomic<bool> hbStop{false};
    std::thread hbThread;
    struct MoveTask {
        std::shared_ptr<std::atomic<bool>> done;
        std::thread thread;
    };
    std::mutex moveMu;
    std::vector<MoveTask> moveThreads;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);

    void reapFinishedMovesLocked() {
        for (auto it = moveThreads.begin(); it != moveThreads.end();) {
            if (it->done && it->done->load(std::memory_order_acquire)) {
                if (it->thread.joinable()) it->thread.join();
                it = moveThreads.erase(it);
            } else {
                ++it;
            }
        }
    }

    ListenTogetherService* owner = nullptr;

    explicit Impl(ListenTogetherService* o, JamStoragePaths p)
        : paths(std::move(p)), deviceId(loadOrCreateDeviceId(paths.jam)), owner(o) {}

    ~Impl() {
        alive->store(false, std::memory_order_release);
        stopTimers();
        std::vector<MoveTask> moves;
        {
            std::scoped_lock lock(moveMu);
            moves.swap(moveThreads);
        }
        for (auto& m : moves) {
            if (m.thread.joinable()) m.thread.join();
        }
        if (client) client->disconnect();
        if (!roomKey.empty()) ::SecureZeroMemory(roomKey.data(), roomKey.size());
    }

    // MQTT callbacks run on the reader. Disconnecting there would join itself.
    void leaveFromReader(std::string message) {
        std::scoped_lock lock(moveMu);
        reapFinishedMovesLocked();
        if (!alive->load(std::memory_order_acquire) || moveThreads.size() >= 8) return;
        auto flag = alive;
        auto done = std::make_shared<std::atomic<bool>>(false);
        moveThreads.push_back({done, std::thread([this, flag, done, message = std::move(message)] {
            if (flag->load(std::memory_order_acquire)) {
                owner->leaveSession(false);
                if (owner->onToast) owner->onToast(message);
            }
            done->store(true, std::memory_order_release);
        })});
    }

    std::string defaultUserName() const {
        if (!customName.empty()) return trimAscii(customName);
        return "Listener";
    }

    std::vector<std::string> brokerOrder(std::string_view preferred) const {
        std::vector<std::string> list;
        auto add = [&](std::string_view b, bool checkPublic) {
            const std::string s = trimAscii(b);
            if (s.empty()) return;
            if (checkPublic && _stricmp(s.c_str(), customBroker.c_str()) != 0) {
                const auto spec = MqttClient::parseBrokerSpec(s);
                if (!ot::core::PublicHostGuard::validateUrl("http://" + spec.host).allowed) {
                    return;
                }
            }
            for (const auto& ex : list) {
                if (_stricmp(ex.c_str(), s.c_str()) == 0) return;
            }
            list.push_back(s);
        };
        add(preferred, true);
        add(customBroker, false);
        for (const char* b : kBuiltInBrokers) add(b, false);
        return list;
    }

    void updateTopicsLocked() {
        const auto h = sha256Bytes(roomId.data(), roomId.size());
        topicBase = h.size() == 32 ? "omnitune/jam/v1/" + hexLower(h.data(), h.size()).substr(0, 24) : "";
    }

    std::vector<uint8_t> sealLocked(std::string_view topic, std::string_view type, const json& body, bool will) {
        const uint64_t seq = will ? ((seqEpoch << 24) | 0x800000ULL) : ((seqEpoch << 24) | (++seqCounter & 0x7FFFFFULL));
        const json env = {{"v", 1}, {"t", type}, {"d", deviceId}, {"s", seq}, {"b", body}};
        if (roomKey.size() != 32) return {};
        return sealJamEnvelope(roomKey.data(), topic, env.dump());
    }

    bool publishEnvelope(std::string_view topic, std::string_view type, const json& body, bool retain = false) {
        std::shared_ptr<MqttClient> c;
        std::vector<uint8_t> sealed;
        {
            std::scoped_lock lock(mu);
            c = client;
            if (!c || !c->connected()) return false;
            sealed = sealLocked(topic, type, body, false);
        }
        return !sealed.empty() && c->publish(topic, sealed.data(), sealed.size(), retain);
    }

    void saveResumeStateLocked() {
        if (!active || inviteLink.empty()) return;
        const fs::path& dst = isHost ? paths.jamHostDat : paths.jamGuestDat;
        if (!dst.empty()) {
            (void)ot::core::Secret::write(
                dst, json({{"invite", inviteLink}, {"at", ot::core::nowUnixSeconds()}}).dump());
        }
    }

    void resetRoomLocked() {
        members.clear();
        bans.clear();
        replay.clear();
        guestPubKeys.clear();
        hostSender.clear();
        hasClockOffset = false;
        clockOffsetMs = 0;
        syncStatusText.clear();
        syncAligned = true;
    }

    void stopTimers() {
        hbStop = true;
        if (hbThread.joinable()) hbThread.join();
    }

    void startTimers() {
        stopTimers();
        hbStop = false;
        auto flag = alive;
        hbThread = std::thread([this, flag] {
            while (!hbStop.load() && flag->load(std::memory_order_relaxed)) {
                for (int i = 0; i < 100 && !hbStop.load(); ++i) ::Sleep(100);
                if (hbStop.load() || !flag->load(std::memory_order_relaxed)) break;
                std::string topic;
                {
                    std::scoped_lock lock(mu);
                    if (!active) continue;
                    topic = topicBase + (isHost ? "/h" : "/g");
                }
                (void)publishEnvelope(topic, "hb", json::object(), false);

                bool pruned = false;
                const int64_t nowMs = static_cast<int64_t>(::GetTickCount64());
                {
                    std::scoped_lock lock(mu);
                    for (auto& m : members) {
                        if (m.deviceId == deviceId) continue;
                        const bool on = (nowMs - m.lastSeenMs) < 35'000;
                        if (m.online != on) {
                            m.online = on;
                            pruned = true;
                        }
                    }
                }
                if (pruned && owner->onChanged) owner->onChanged();
            }
        });
    }

    void connectWithFailover(const std::vector<std::string>& brokers) {
        std::string topicAll;
        std::string willTopic;
        std::vector<uint8_t> willPayload;
        {
            std::scoped_lock lock(mu);
            updateTopicsLocked();
            if (topicBase.empty()) { connected = false; return; }
            topicAll = topicBase + "/#";
            seqEpoch = static_cast<uint64_t>(ot::core::nowUnixSeconds());
            seqCounter = 0;
            willTopic = topicBase + (isHost ? "/h" : "/g");
            willPayload = sealLocked(willTopic, "bye", json({{"reason", isHost ? "away" : "lost"}}), true);
        }

        for (const auto& broker : brokers) {
            auto nextClient = std::make_unique<MqttClient>();
            nextClient->setOnMessage([this](std::string_view topic, const uint8_t* wire, std::size_t size) {
                onMqttMessage(topic, wire, size);
            });
            MqttClient::ConnectOptions opt;
            opt.broker = broker;
            const auto spec = MqttClient::parseBrokerSpec(broker);
            if (spec.rejected || spec.host.empty()) continue;
            // Pin resolved public IP for untrusted/remote brokers to prevent DNS rebinding TOCTOU.
            const bool isCustom = !customBroker.empty() && _stricmp(broker.c_str(), customBroker.c_str()) == 0;
            if (!isCustom) {
                std::wstring pinnedIpW;
                const auto check = ot::core::PublicHostGuard::validateAndResolve("http://" + spec.host, pinnedIpW);
                if (!check.allowed || pinnedIpW.empty()) {
                    ot::core::Log::warn(kTag, "Blocked non-public broker " + broker + ": " + check.reason);
                    continue;
                }
                const std::string pinnedIp = ot::core::toUtf8(pinnedIpW);
                opt.broker = (pinnedIp.find(':') != std::string::npos ? "[" + pinnedIp + "]" : pinnedIp) + ":" + spec.port;
                opt.useTls = spec.tls;
                opt.tlsServerName = spec.host;
            }
            const auto rnd = randomBytes(4);
            if (rnd.size() != 4 || willPayload.empty()) continue;
            opt.clientId = "ot_" + deviceId.substr(0, (std::min<std::size_t>)(10, deviceId.size())) + "_" +
                           hexLower(rnd.data(), rnd.size());
            opt.willTopic = willTopic;
            opt.willPayload = willPayload;
            opt.willRetain = false;
            opt.keepAliveSec = 30;
            opt.timeoutMs = 5000;
            std::string err;
            if (nextClient->connect(opt, &err) && nextClient->subscribe(topicAll)) {
                std::scoped_lock lock(mu);
                client = std::move(nextClient);
                activeBroker = broker;
                connected = true;
                return;
            }
            ot::core::Log::warn(kTag, "Broker " + broker + " failed: " + err);
        }
        std::scoped_lock lock(mu);
        connected = false;
    }

    void onMqttMessage(std::string_view topic, const uint8_t* wire, std::size_t size) {
        std::vector<uint8_t> keyCopy;
        bool currentlyHost = false;
        {
            std::scoped_lock lock(mu);
            if (roomKey.size() != 32 || !active) return;
            keyCopy = roomKey;
            currentlyHost = isHost;
        }
        const auto plain = openJamEnvelope(keyCopy.data(), topic, wire, size);
        if (!plain) return;
        const json doc = json::parse(*plain, nullptr, false);
        if (!doc.is_object() || !doc.contains("v") || !doc["v"].is_number_integer() ||
            doc["v"] != 1 || !doc.contains("t") || !doc["t"].is_string() ||
            !doc.contains("d") || !doc["d"].is_string() || !doc.contains("s") ||
            !doc["s"].is_number_unsigned() || !doc.contains("b") || !doc["b"].is_object()) return;
        const std::string type = doc.value("t", std::string{});
        const std::string sender = doc.value("d", std::string{});
        const uint64_t seq = doc.value("s", uint64_t{0});
        const json body = doc["b"];
        if (!detail::validMessageBody(type, body)) return;
        if (type.empty() || sender.empty() || sender.size() > 64 || sender == deviceId) return;

        {
            std::scoped_lock lock(mu);
            if (bans.contains(sender)) return;
            const bool registered = std::any_of(members.begin(), members.end(),
                [&](const JamMember& m) { return m.deviceId == sender; });
            // A host admits new guests only through hello. Guests learn the host
            // and other members from the authenticated state announcement.
            const bool admission = currentlyHost ? (type == "hello" && members.size() < kMaxMembers &&
                topic == topicBase + "/g") : (type == "state" && topic == topicBase + "/state");
            if (!registered && !admission) return;
            if (!currentlyHost && topic == topicBase + "/h" && sender != hostSender) return;
            if (!currentlyHost && topic == topicBase + "/state") {
                if (!hostSender.empty() && hostSender != sender) return;
                if (hostSender.empty()) hostSender = sender;
            }
            if (!detail::acceptReplay(replay, sender, seq)) return;
        }

        const int64_t nowMs = static_cast<int64_t>(::GetTickCount64());
        auto endsWith = [](std::string_view s, std::string_view suffix) {
            return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
        };

        if (endsWith(topic, "/state") && !currentlyHost) {
            bool kicked = false;
            ot::catalog::Track curTrack;
            bool hasCur = false;
            std::vector<ot::catalog::Track> qList;
            int64_t targetPos = 0;
            bool playing = false;
            bool away = false;
            bool gcc = true;
            float speed = 1.0f;
            std::string kind = "music";
            std::string pingTopic;
            {
                std::scoped_lock lock(mu);
                hostName = body.value("hostName", std::string{"Host"});
                guestsCanControl = body.value("gc", true);
                gcc = guestsCanControl;
                const int64_t posMs = body.value("posMs", int64_t{0});
                playing = body.value("playing", false);
                away = body.value("away", false);
                speed = ListenTogetherService::normalizePlaybackSpeed(body.value("speed", 1.0f));
                kind = ListenTogetherService::normalizeMediaKind(body.value("kind", std::string{"music"}));
                playbackSpeed = speed;
                mediaKind = kind;

                if (const auto bansEl = body.find("bans"); bansEl != body.end() && bansEl->is_array()) {
                    for (const auto& b : *bansEl) {
                        if (b.is_string() && b.get<std::string>() == deviceId) {
                            kicked = true;
                            break;
                        }
                    }
                }
                if (!kicked) {
                    if (const auto mEl = body.find("members"); mEl != body.end() && mEl->is_array()) {
                        members.clear();
                        for (const auto& m : *mEl) {
                            if (!m.is_object()) continue;
                            members.push_back({m.value("d", std::string{}), m.value("n", std::string{"Listener"}),
                                               m.value("o", true), m.value("h", false), nowMs});
                        }
                    }
                    if (const auto cEl = body.find("cur"); cEl != body.end() && cEl->is_string()) {
                        const json tj = json::parse(cEl->get<std::string>(), nullptr, false);
                        if (tj.is_object()) {
                            curTrack = trackFromDto(tj);
                            matchVideoId = curTrack.videoId;
                            hasCur = true;
                        }
                    }
                    if (const auto qEl = body.find("q"); qEl != body.end() && qEl->is_array()) {
                        for (const auto& it : *qEl) {
                            if (!it.is_string()) continue;
                            const json tj = json::parse(it.get<std::string>(), nullptr, false);
                            if (tj.is_object()) qList.push_back(trackFromDto(tj));
                        }
                    }
                    const int64_t drift = hasClockOffset ? std::clamp<int64_t>(clockOffsetMs, -2000, 2000) : 0;
                    targetPos = (std::max<int64_t>)(0, posMs + (playing ? drift : 0));
                    syncStatusText = away ? "Host paused / away" : ("Synced · +/-" + std::to_string(std::llabs(drift)) + " ms");
                    syncAligned = !away;
                    pingTopic = topicBase + "/g";
                }
            }
            if (kicked) {
                leaveFromReader("You were removed from the Listen Together session");
                return;
            }
            (void)publishEnvelope(pingTopic, "ping", {{"t", nowMs}});
            if (owner->onRemoteState) owner->onRemoteState(hasCur ? &curTrack : nullptr, qList, targetPos, playing && !away, gcc);
            if (owner->onRemotePlaybackMeta) owner->onRemotePlaybackMeta(speed, kind);
            if (owner->onChanged) owner->onChanged();
        } else if (endsWith(topic, "/h") && !currentlyHost) {
            if (type == "pong" && body.contains("t")) {
                const std::string to = body.value("to", std::string{});
                if (!to.empty() && to != deviceId) return;
                const int64_t rtt = nowMs - body.value("t", nowMs);
                if (rtt >= 0 && rtt < 3000) {
                    {
                        std::scoped_lock lock(mu);
                        clockOffsetMs = rtt / 2;
                        hasClockOffset = true;
                        syncStatusText = "Synced · RTT " + std::to_string(rtt) + " ms";
                        syncAligned = true;
                    }
                    if (owner->onChanged) owner->onChanged();
                }
            } else if (type == "kick" && body.value("d", std::string{}) == deviceId) {
                leaveFromReader("Removed from session");
            } else if (type == "end") {
                leaveFromReader("Host ended the Listen Together session");
            } else if (type == "move") {
                std::string nextInv;
                bool hasEcdh = false;
                std::optional<std::vector<uint8_t>> shared;
                const bool hasHandoff = body.contains("handoffs") && body["handoffs"].is_object() &&
                                        body.contains("hpk") && body["hpk"].is_string();
                {
                    std::scoped_lock lock(mu);
                    hasEcdh = guestEcdh && guestEcdh->valid();
                    if (hasHandoff && hasEcdh) {
                        if (const auto hpkBytes = base64UrlDecode(body["hpk"].get<std::string>());
                            hpkBytes && hpkBytes->size() == 64) {
                            shared = guestEcdh->deriveSharedKey(*hpkBytes);
                        }
                    }
                }
                if (hasHandoff) {
                    const auto& handoffs = body["handoffs"];
                    const auto mine = handoffs.find(deviceId);
                    if (mine != handoffs.end() && mine->is_string() && shared && shared->size() == 32) {
                        if (const auto sealed = base64UrlDecode(mine->get<std::string>())) {
                            const std::string aad = std::string(topic) + ":" + deviceId;
                            if (const auto opened = openJamEnvelope(shared->data(), aad, sealed->data(), sealed->size())) {
                                nextInv = *opened;
                            }
                        }
                    }
                } else if (body.contains("invite") && body["invite"].is_string()) {
                    if (hasEcdh) {
                        // Never accept a legacy room-key-only downgrade envelope on ECDH-capable guests.
                        ot::core::Log::warn(kTag, "Rejected legacy non-ECDH move envelope on ECDH-capable guest");
                    } else {
                        nextInv = body.value("invite", std::string{});
                    }
                }
                if (!nextInv.empty() && alive->load(std::memory_order_acquire)) {
                    const std::string nm = defaultUserName();
                    const auto aliveFlag = alive;
                    std::scoped_lock lock(moveMu);
                    reapFinishedMovesLocked();
                    if (aliveFlag->load(std::memory_order_acquire) && moveThreads.size() < 8) {
                        auto done = std::make_shared<std::atomic<bool>>(false);
                        moveThreads.push_back({done, std::thread([this, aliveFlag, done, nextInv, nm] {
                            if (aliveFlag->load(std::memory_order_acquire)) {
                                owner->joinSession(nextInv, nm);
                            }
                            done->store(true, std::memory_order_release);
                        })});
                    }
                }
            } else if (type == "hb") {
                std::scoped_lock lock(mu);
                for (auto& m : members) {
                    if (m.deviceId == sender) {
                        m.lastSeenMs = nowMs;
                        m.online = true;
                        break;
                    }
                }
            }
        } else if (endsWith(topic, "/g") && currentlyHost) {
            if (type == "hello") {
                {
                    std::scoped_lock lock(mu);
                    const std::string nm = body.value("name", std::string{"Guest"});
                    auto it = std::find_if(members.begin(), members.end(),
                                           [&](const JamMember& m) { return m.deviceId == sender; });
                    if (it == members.end() && members.size() < kMaxMembers) {
                        members.push_back({sender, nm, true, false, nowMs});
                    } else if (it != members.end()) {
                        it->name = nm;
                        it->online = true;
                        it->lastSeenMs = nowMs;
                    }
                    if (body.contains("pk") && body["pk"].is_string()) {
                        if (auto pk = base64UrlDecode(body["pk"].get<std::string>()); pk && pk->size() == 64) {
                            guestPubKeys[sender] = std::move(*pk);
                        }
                    }
                }
                if (owner->onChanged) owner->onChanged();
            } else if (type == "hb") {
                std::scoped_lock lock(mu);
                for (auto& m : members) {
                    if (m.deviceId == sender) {
                        m.online = true;
                        m.lastSeenMs = nowMs;
                        break;
                    }
                }
            } else if (type == "bye") {
                {
                    std::scoped_lock lock(mu);
                    // Preserve replay window across "bye" so captured packets cannot be replayed.
                    for (auto& m : members) {
                        if (m.deviceId == sender) {
                            m.online = false;
                            break;
                        }
                    }
                }
                if (owner->onChanged) owner->onChanged();
            } else if (type == "ping" && body.contains("t")) {
                std::string hTopic;
                {
                    std::scoped_lock lock(mu);
                    hTopic = topicBase + "/h";
                }
                (void)publishEnvelope(hTopic, "pong", {{"t", body.value("t", nowMs)}, {"to", sender}});
            } else if (type == "req") {
                const std::string action = body.value("a", std::string{});
                std::string gName = "Guest";
                bool allowCtrl = false;
                {
                    std::scoped_lock lock(mu);
                    allowCtrl = guestsCanControl;
                    for (const auto& m : members) {
                        if (m.deviceId == sender) {
                            gName = m.name;
                            break;
                        }
                    }
                }
                if (action == "add" && body.contains("tr") && body["tr"].is_string()) {
                    const json tj = json::parse(body["tr"].get<std::string>(), nullptr, false);
                    if (tj.is_object() && owner->onGuestAddRequest) {
                        owner->onGuestAddRequest(trackFromDto(tj), gName);
                    }
                } else if (action == "match") {
                    const std::string tid = body.value("trackId", std::string{});
                    const std::string vid = body.value("videoId", std::string{});
                    if (!vid.empty() && vid.size() <= 32) {
                        {
                            std::scoped_lock lock(mu);
                            matchVideoId = vid;
                        }
                        if (owner->onGuestMatchVideoId) owner->onGuestMatchVideoId(tid, vid, gName);
                    }
                } else if (allowCtrl &&
                           (action == "toggle" || action == "next" || action == "prev" || action == "seek")) {
                    if (owner->onGuestTransportRequest) {
                        owner->onGuestTransportRequest(action, body.value("posMs", int64_t{0}));
                    }
                }
            }
        }
    }
};

JamStoragePaths JamStoragePaths::defaults() {
    const auto& ap = ot::core::AppPaths::get();
    return {ap.jam, ap.jamHostDat, ap.jamGuestDat};
}

ListenTogetherService::ListenTogetherService(JamStoragePaths paths)
    : _impl(std::make_unique<Impl>(this, std::move(paths))) {}

ListenTogetherService::~ListenTogetherService() {
    if (_impl) _impl->alive->store(false, std::memory_order_release);
}

std::string ListenTogetherService::deviceId() const { return _impl->deviceId; }

std::string ListenTogetherService::myName() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->defaultUserName();
}

void ListenTogetherService::setMyName(std::string name) {
    std::scoped_lock lock(_impl->mu);
    _impl->customName = std::move(name);
}

void ListenTogetherService::setPreferredBroker(std::string broker) {
    std::scoped_lock lock(_impl->mu);
    _impl->customBroker = std::move(broker);
}

std::string ListenTogetherService::formatInvite(const std::vector<uint8_t>& roomId, const std::vector<uint8_t>& key,
                                                std::string_view broker) {
    return "omnitune://jam/" + base64UrlEncode(roomId.data(), roomId.size()) + "|" +
           base64UrlEncode(key.data(), key.size()) + "|" + std::string(broker);
}

bool ListenTogetherService::tryParseInvite(std::string_view input, std::vector<uint8_t>& roomIdOut,
                                           std::vector<uint8_t>& keyOut, std::string& brokerOut) {
    roomIdOut.clear();
    keyOut.clear();
    brokerOut.clear();
    std::string s = trimAscii(input);
    s = stripScheme(s, "omnitune://jam/");
    s = stripScheme(s, "shadetube://jam/");
    const std::size_t p1 = s.find('|');
    if (p1 == std::string::npos) return false;
    const std::size_t p2 = s.find('|', p1 + 1);
    const std::string_view idPart = std::string_view(s).substr(0, p1);
    const std::string_view keyPart =
        p2 == std::string::npos ? std::string_view(s).substr(p1 + 1) : std::string_view(s).substr(p1 + 1, p2 - p1 - 1);
    const std::string_view bPart = p2 == std::string::npos ? std::string_view{} : std::string_view(s).substr(p2 + 1);

    const auto decId = base64UrlDecode(idPart);
    const auto decKey = base64UrlDecode(keyPart);
    if (!decId || !decKey || decId->size() < 8 || decKey->size() != 32) return false;
    roomIdOut = *decId;
    keyOut = *decKey;
    brokerOut = std::string(bPart);
    return true;
}

bool ListenTogetherService::startHostSession(std::string hostName, const ot::catalog::Track* current,
                                           const std::vector<ot::catalog::Track>& queue, int64_t posMs, bool playing) {
    if (_impl->deviceId.empty()) return false;
    leaveSession(false);
    std::vector<std::string> brokers;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->resetRoomLocked();
        _impl->roomId = randomBytes(12);
        _impl->roomKey = randomBytes(32);
        if (_impl->roomId.size() != 12 || _impl->roomKey.size() != 32) {
            _impl->roomId.clear();
            _impl->roomKey.clear();
            return false;
        }
        _impl->roomCode = upperAscii(hexLower(_impl->roomId.data(), 4));
        _impl->hostName = trimAscii(hostName).empty() ? _impl->defaultUserName() : trimAscii(hostName);
        _impl->isHost = true;
        _impl->active = true;
        _impl->guestsCanControl = true;
        _impl->members.push_back({_impl->deviceId, _impl->hostName, true, true, static_cast<int64_t>(::GetTickCount64())});
        brokers = _impl->brokerOrder({});
    }
    _impl->connectWithFailover(brokers);
    {
        std::scoped_lock lock(_impl->mu);
        _impl->inviteLink = formatInvite(_impl->roomId, _impl->roomKey, _impl->activeBroker);
        _impl->saveResumeStateLocked();
    }
    broadcastHostState(current, queue, posMs, playing, false);
    _impl->startTimers();
    if (onChanged) onChanged();
    return snapshot().connected;
}

bool ListenTogetherService::joinSession(std::string_view inviteOrCode, std::string guestName) {
    const std::string raw = trimAscii(inviteOrCode);
    if (raw.empty() || _impl->deviceId.empty()) return false;
    leaveSession(false);

    std::string preferredBroker;
    std::vector<std::string> brokers;
    std::string gTopic;
    std::string gName;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->resetRoomLocked();
        if (!tryParseInvite(raw, _impl->roomId, _impl->roomKey, preferredBroker)) {
            // Reject low-entropy bare 8-hex-char room codes: require full 256-bit key material in invite links.
            ot::core::Log::warn(kTag, "Rejected join attempt without full 256-bit invite key material");
            if (onToast) onToast("Full invite link with 256-bit key is required to join a session.");
            return false;
        }
        _impl->roomCode = upperAscii(hexLower(_impl->roomId.data(), (std::min<std::size_t>)(4, _impl->roomId.size())));
        _impl->inviteLink = raw;
        _impl->isHost = false;
        _impl->active = true;
        gName = trimAscii(guestName).empty() ? _impl->defaultUserName() : trimAscii(guestName);
        _impl->members.push_back({_impl->deviceId, gName, true, false, static_cast<int64_t>(::GetTickCount64())});
        _impl->syncStatusText = "Connecting...";
        _impl->syncAligned = false;
        brokers = _impl->brokerOrder(preferredBroker);
    }
    _impl->connectWithFailover(brokers);
    std::string gPubB64;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->guestEcdh = EcdhP256Key::generate();
        if (_impl->guestEcdh && _impl->guestEcdh->valid()) {
            const auto pk = _impl->guestEcdh->publicKey();
            if (pk.size() == 64) gPubB64 = base64UrlEncode(pk.data(), pk.size());
        }
        gTopic = _impl->topicBase + "/g";
        _impl->saveResumeStateLocked();
    }
    json helloBody = {{"name", gName}, {"pv", 2}};
    if (!gPubB64.empty()) helloBody["pk"] = std::move(gPubB64);
    (void)_impl->publishEnvelope(gTopic, "hello", helloBody);
    _impl->startTimers();
    if (onChanged) onChanged();
    return snapshot().connected;
}

bool ListenTogetherService::tryResumeSession() {
    const int64_t nowSec = ot::core::nowUnixSeconds();
    if (!_impl->paths.jamHostDat.empty()) {
        std::error_code ec;
        if (fs::exists(_impl->paths.jamHostDat, ec)) {
            if (const auto raw = ot::core::Secret::read(_impl->paths.jamHostDat)) {
                const json doc = json::parse(*raw, nullptr, false);
                if (doc.is_object() && (nowSec - doc.value("at", int64_t{0})) <= kResumeWindowSec) {
                    const std::string inv = doc.value("invite", std::string{});
                    std::vector<uint8_t> rId, rKey;
                    std::string brk;
                    if (tryParseInvite(inv, rId, rKey, brk)) {
                        leaveSession(false);
                        std::vector<std::string> brokers;
                        {
                            std::scoped_lock lock(_impl->mu);
                            _impl->resetRoomLocked();
                            _impl->roomId = std::move(rId);
                            _impl->roomKey = std::move(rKey);
                            _impl->roomCode = upperAscii(hexLower(_impl->roomId.data(), 4));
                            _impl->hostName = _impl->defaultUserName();
                            _impl->isHost = true;
                            _impl->active = true;
                            _impl->inviteLink = inv;
                            _impl->members.push_back(
                                {_impl->deviceId, _impl->hostName, true, true, static_cast<int64_t>(::GetTickCount64())});
                            brokers = _impl->brokerOrder(brk);
                        }
                        _impl->connectWithFailover(brokers);
                        _impl->startTimers();
                        if (onChanged) onChanged();
                        return true;
                    }
                }
            }
            fs::remove(_impl->paths.jamHostDat, ec);
        }
    }
    if (!_impl->paths.jamGuestDat.empty()) {
        std::error_code ec;
        if (fs::exists(_impl->paths.jamGuestDat, ec)) {
            if (const auto raw = ot::core::Secret::read(_impl->paths.jamGuestDat)) {
                const json doc = json::parse(*raw, nullptr, false);
                if (doc.is_object() && (nowSec - doc.value("at", int64_t{0})) <= kResumeWindowSec) {
                    const std::string inv = doc.value("invite", std::string{});
                    if (!inv.empty()) return joinSession(inv, myName());
                }
            }
            fs::remove(_impl->paths.jamGuestDat, ec);
        }
    }
    return false;
}

float ListenTogetherService::normalizePlaybackSpeed(float speed) {
    if (!std::isfinite(speed)) return 1.0f;
    if (speed < 0.5f) return 0.5f;
    if (speed > 3.0f) return 3.0f;
    return speed;
}

std::string ListenTogetherService::normalizeMediaKind(std::string_view kind) {
    if (kind == "podcast") return "podcast";
    if (kind == "radio") return "radio";
    return "music";
}

void ListenTogetherService::broadcastHostState(const ot::catalog::Track* current,
                                               const std::vector<ot::catalog::Track>& upcoming, int64_t posMs,
                                               bool playing, bool away, float playbackSpeed,
                                               std::string_view mediaKind) {
    std::string stateTopic;
    json payload;
    const float normSpeed = normalizePlaybackSpeed(playbackSpeed);
    const std::string normKind = normalizeMediaKind(mediaKind);
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->active || !_impl->isHost) return;
        _impl->playbackSpeed = normSpeed;
        _impl->mediaKind = normKind;
        _impl->matchVideoId = current ? current->videoId : std::string{};
        stateTopic = _impl->topicBase + "/state";
        json qArr = json::array();
        for (std::size_t i = 0; i < upcoming.size() && i < 50; ++i) {
            qArr.push_back(trackToDto(upcoming[i]).dump());
        }
        json bansArr = json::array();
        for (const auto& b : _impl->bans) bansArr.push_back(b);
        json memArr = json::array();
        for (const auto& m : _impl->members) {
            memArr.push_back({{"d", m.deviceId}, {"n", m.name}, {"h", m.host}, {"o", m.online}});
        }
        payload = {
            {"hostName", _impl->hostName},
            {"gc", _impl->guestsCanControl},
            {"posMs", posMs},
            {"playing", playing},
            {"away", away},
            {"speed", normSpeed},
            {"kind", normKind},
            {"cur", current ? json(trackToDto(*current).dump()) : json(nullptr)},
            {"q", std::move(qArr)},
            {"bans", std::move(bansArr)},
            {"members", std::move(memArr)},
        };
    }
    (void)_impl->publishEnvelope(stateTopic, "state", payload, true);
}

void ListenTogetherService::requestGuestAdd(const ot::catalog::Track& track) {
    std::string topic;
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->active || _impl->isHost) return;
        topic = _impl->topicBase + "/g";
    }
    (void)_impl->publishEnvelope(topic, "req", {{"a", "add"}, {"tr", trackToDto(track).dump()}});
}

void ListenTogetherService::requestGuestTransport(std::string_view action, int64_t posMs) {
    std::string topic;
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->active || _impl->isHost || !_impl->guestsCanControl) return;
        topic = _impl->topicBase + "/g";
    }
    (void)_impl->publishEnvelope(topic, "req", {{"a", action}, {"posMs", posMs}});
}

void ListenTogetherService::requestGuestMatchVideoId(std::string_view trackId, std::string_view videoId) {
    if (videoId.empty() || videoId.size() > 32) return;
    std::string topic;
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->active || _impl->isHost) return;
        _impl->matchVideoId = std::string(videoId);
        topic = _impl->topicBase + "/g";
    }
    (void)_impl->publishEnvelope(topic, "req", {{"a", "match"}, {"trackId", std::string(trackId)}, {"videoId", std::string(videoId)}});
}

void ListenTogetherService::setGuestsControl(bool allow) {
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->isHost) return;
        _impl->guestsCanControl = allow;
    }
    if (onChanged) onChanged();
}

void ListenTogetherService::removeMember(std::string_view memberDeviceId) {
    std::string topic;
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->isHost || memberDeviceId.empty() || memberDeviceId == _impl->deviceId) return;
        _impl->bans.insert(std::string(memberDeviceId));
        _impl->guestPubKeys.erase(std::string(memberDeviceId));
        _impl->replay.erase(std::string(memberDeviceId));
        _impl->members.erase(
            std::remove_if(_impl->members.begin(), _impl->members.end(),
                           [&](const JamMember& m) { return m.deviceId == memberDeviceId; }),
            _impl->members.end());
        topic = _impl->topicBase + "/h";
    }
    (void)_impl->publishEnvelope(topic, "kick", {{"d", memberDeviceId}});
    if (onChanged) onChanged();
}

std::string ListenTogetherService::rotateInvite(const ot::catalog::Track* current,
                                                const std::vector<ot::catalog::Track>& queue, int64_t posMs,
                                                bool playing) {
    std::vector<uint8_t> nextId = randomBytes(12);
    std::vector<uint8_t> nextKey = randomBytes(32);
    if (nextId.size() != 12 || nextKey.size() != 32) return {};
    std::string oldHTopic;
    std::string newInvite;
    std::string subAll;
    json moveBody = json::object();
    {
        std::scoped_lock lock(_impl->mu);
        if (!_impl->isHost) return _impl->inviteLink;
        oldHTopic = _impl->topicBase + "/h";
        newInvite = formatInvite(nextId, nextKey, _impl->activeBroker);
        const auto hostEph = EcdhP256Key::generate();
        json handoffs = json::object();
        bool anySealed = false;
        for (const auto& m : _impl->members) {
            if (m.deviceId == _impl->deviceId || _impl->bans.contains(m.deviceId)) continue;
            const auto pkIt = _impl->guestPubKeys.find(m.deviceId);
            if (hostEph && hostEph->valid() && pkIt != _impl->guestPubKeys.end() && pkIt->second.size() == 64) {
                if (const auto shared = hostEph->deriveSharedKey(pkIt->second); shared && shared->size() == 32) {
                    const std::string aad = oldHTopic + ":" + m.deviceId;
                    const auto sealed = sealJamEnvelope(shared->data(), aad, newInvite);
                    if (!sealed.empty()) {
                        handoffs[m.deviceId] = base64UrlEncode(sealed.data(), sealed.size());
                        anySealed = true;
                        continue;
                    }
                }
            }
            ot::core::Log::warn(kTag, "Skipping rotated invite handoff for member without valid ECDH key: " + m.deviceId);
        }
        if (anySealed && hostEph && hostEph->valid()) {
            const auto hpk = hostEph->publicKey();
            if (hpk.size() == 64) {
                moveBody["hpk"] = base64UrlEncode(hpk.data(), hpk.size());
                moveBody["handoffs"] = std::move(handoffs);
            }
        }
        // Never seal newInvite under the old room key; revoked/banned devices must not be able to recover it.
    }
    if (!moveBody.empty()) {
        (void)_impl->publishEnvelope(oldHTopic, "move", moveBody);
    }

    std::shared_ptr<MqttClient> rawClient;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->roomId = std::move(nextId);
        _impl->roomKey = std::move(nextKey);
        _impl->roomCode = upperAscii(hexLower(_impl->roomId.data(), 4));
        _impl->inviteLink = newInvite;
        // Preserve _impl->bans across room rotation so banned devices cannot rejoin the rotated room.
        _impl->replay.clear();
        _impl->updateTopicsLocked();
        subAll = _impl->topicBase + "/#";
        _impl->saveResumeStateLocked();
        rawClient = _impl->client;
    }
    if (rawClient && rawClient->connected()) (void)rawClient->subscribe(subAll);
    broadcastHostState(current, queue, posMs, playing, false);
    if (onChanged) onChanged();
    return newInvite;
}

JamSnapshot ListenTogetherService::snapshot() const {
    std::scoped_lock lock(_impl->mu);
    JamSnapshot s;
    s.active = _impl->active;
    s.isHost = _impl->isHost;
    s.connected = _impl->connected && _impl->client && _impl->client->connected();
    s.activeBroker = _impl->activeBroker;
    s.roomCode = _impl->roomCode;
    s.inviteLink = _impl->inviteLink;
    s.hostName = _impl->hostName;
    s.guestsCanControl = _impl->guestsCanControl;
    s.syncStatusText = _impl->syncStatusText;
    s.syncAligned = _impl->syncAligned;
    s.mediaKind = _impl->mediaKind;
    s.playbackSpeed = _impl->playbackSpeed;
    s.matchVideoId = _impl->matchVideoId;
    s.members = _impl->members;
    return s;
}

void ListenTogetherService::leaveSession(bool notifyEnd) {
    std::string tH, tS, tG;
    bool wasActive = false;
    bool wasHost = false;
    {
        std::scoped_lock lock(_impl->mu);
        wasActive = _impl->active;
        wasHost = _impl->isHost;
        tH = _impl->topicBase + "/h";
        tS = _impl->topicBase + "/state";
        tG = _impl->topicBase + "/g";
    }
    if (wasActive) {
        if (wasHost && notifyEnd) {
            (void)_impl->publishEnvelope(tH, "end", json::object());
            (void)_impl->publishEnvelope(tS, "state", {{"ended", true}}, true);
        } else if (!wasHost) {
            (void)_impl->publishEnvelope(tG, "bye", json::object());
        }
    }
    _impl->stopTimers();
    std::shared_ptr<MqttClient> oldClient;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->active = false;
        _impl->isHost = false;
        _impl->connected = false;
        _impl->resetRoomLocked();
        oldClient = std::move(_impl->client);
    }
    if (oldClient) oldClient->disconnect();
    std::error_code ec;
    if (!_impl->paths.jamHostDat.empty()) fs::remove(_impl->paths.jamHostDat, ec);
    if (!_impl->paths.jamGuestDat.empty()) fs::remove(_impl->paths.jamGuestDat, ec);
    if (onChanged) onChanged();
}

} // namespace ot::social
