#pragma once
// Listen Together E2E encrypted room sessions matching v0.2.1 ListenTogetherService:
// AES-256-GCM J\x01 envelopes over MQTT 3.1.1 with broker failover, anti-replay 64-bit sliding window,
// ping/pong drift estimation, member list + kick/ban + invite rotation, and 10-min DPAPI resume state.

#include "catalog/Models.h"
#include "core/AppPaths.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ot::social {

struct JamMember {
    std::string deviceId;
    std::string name;
    bool online = true;
    bool host = false;
    int64_t lastSeenMs = 0;

    friend bool operator==(const JamMember&, const JamMember&) = default;
};

struct JamSnapshot {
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
    std::string mediaKind = "music"; // "music" | "podcast" | "radio"
    float playbackSpeed = 1.0f;
    std::string matchVideoId;
    std::vector<JamMember> members;
    // D8-03: Shared queue guest attribution & strict monotonic add-order sequence.
    struct QueueAttribution {
        std::string trackId;
        std::string addedBy;
        uint64_t addSeq = 0;
        friend bool operator==(const QueueAttribution&, const QueueAttribution&) = default;
    };
    std::vector<QueueAttribution> queueAttributions;
};

struct JamStoragePaths {
    std::filesystem::path jam;
    std::filesystem::path jamHostDat;
    std::filesystem::path jamGuestDat;
    static JamStoragePaths defaults();
};

class ListenTogetherService {
public:
    explicit ListenTogetherService(JamStoragePaths paths = JamStoragePaths::defaults());
    ~ListenTogetherService();
    ListenTogetherService(const ListenTogetherService&) = delete;
    ListenTogetherService& operator=(const ListenTogetherService&) = delete;

    std::string deviceId() const;
    std::string myName() const;
    void setMyName(std::string name);
    void setPreferredBroker(std::string broker);

    bool startHostSession(std::string hostName = {}, const ot::catalog::Track* current = nullptr,
                          const std::vector<ot::catalog::Track>& queue = {}, int64_t posMs = 0,
                          bool playing = false);
    bool joinSession(std::string_view inviteOrCode, std::string guestName = {});
    bool tryResumeSession();
    void leaveSession(bool notifyEnd = true);

    void broadcastHostState(const ot::catalog::Track* current, const std::vector<ot::catalog::Track>& upcoming,
                            int64_t posMs, bool playing, bool away = false, float playbackSpeed = 1.0f,
                            std::string_view mediaKind = "music");
    void requestGuestAdd(const ot::catalog::Track& track);
    void requestGuestTransport(std::string_view action, int64_t posMs = 0);
    void requestGuestMatchVideoId(std::string_view trackId, std::string_view videoId);
    void setGuestsControl(bool allow);
    void removeMember(std::string_view deviceId);
    std::string rotateInvite(const ot::catalog::Track* current, const std::vector<ot::catalog::Track>& queue,
                             int64_t posMs, bool playing);

    JamSnapshot snapshot() const;

    std::function<void()> onChanged;
    std::function<void(const ot::catalog::Track* current, const std::vector<ot::catalog::Track>& queue, int64_t posMs,
                       bool playing, bool guestsCanControl)>
        onRemoteState;
    std::function<void(float playbackSpeed, std::string mediaKind)> onRemotePlaybackMeta;
    std::function<void(const ot::catalog::Track& track, std::string guestName)> onGuestAddRequest;
    std::function<void(std::string action, int64_t posMs)> onGuestTransportRequest;
    std::function<void(std::string trackId, std::string videoId, std::string guestName)> onGuestMatchVideoId;
    std::function<void(std::string message)> onToast;

    // Pure helpers exposed for deterministic offline & interop tests.
    static std::string formatInvite(const std::vector<uint8_t>& roomId, const std::vector<uint8_t>& key,
                                    std::string_view broker);
    static bool tryParseInvite(std::string_view input, std::vector<uint8_t>& roomIdOut,
                               std::vector<uint8_t>& keyOut, std::string& brokerOut);
    static float normalizePlaybackSpeed(float speed);
    static std::string normalizeMediaKind(std::string_view kind);

    struct ReplayWindow {
        uint64_t top = 0;
        uint64_t bits = 0;
        bool any = false;
        bool accept(uint64_t seq);
    };

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace ot::social
