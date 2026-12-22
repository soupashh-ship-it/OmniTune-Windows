// Tests for ot_social (ListenTogetherService & BlendService): BCrypt AES-256-GCM envelopes,
// invite codec, 64-bit sliding anti-replay window, FNV-1a taste profile decay, 70/30 cubic match %,
// DPAPI persistence, and live 127.0.0.1 loopback MQTT 3.1.1 broker E2E session & Blend sync.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "TestHarness.h"
#include "social/JamValidation.h"
#include <limits>
#include "social/BlendService.h"
#include "social/EnvelopeCrypto.h"
#include "social/ListenTogether.h"
#include "social/MqttLite.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

namespace fs = std::filesystem;

ot::social::JamStoragePaths makeJamPaths(const fs::path& root) {
    std::error_code ec;
    fs::create_directories(root, ec);
    return {root / L"jam.json", root / L"jam-host.dat", root / L"jam-guest.dat"};
}

struct TempDir {
    fs::path path;
    explicit TempDir(const wchar_t* tag) {
        wchar_t tmp[MAX_PATH]{};
        ::GetTempPathW(MAX_PATH, tmp);
        path = fs::path(tmp) / (std::wstring(L"ot-social-test-") + tag + L"-" + std::to_wstring(::GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(path, ec);
        ec.clear();
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// Minimal in-process loopback MQTT 3.1.1 broker supporting QoS 0 CONNECT/SUBSCRIBE/PUBLISH(+Retain)/PINGREQ/DISCONNECT.
class LoopbackMqttBroker {
public:
    ~LoopbackMqttBroker() { stop(); }

    bool start() {
        WSADATA wsa{};
        if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        _wsa = true;
        _listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (_listen == INVALID_SOCKET) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = 0;
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::bind(_listen, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
            ::listen(_listen, 16) != 0) {
            stop();
            return false;
        }
        int len = sizeof(addr);
        ::getsockname(_listen, reinterpret_cast<sockaddr*>(&addr), &len);
        _port = ::ntohs(addr.sin_port);
        _stop = false;
        _acceptThread = std::thread([this] { acceptLoop(); });
        return true;
    }

    uint16_t port() const { return _port; }

    void stop() {
        _stop = true;
        if (_listen != INVALID_SOCKET) {
            ::closesocket(_listen);
            _listen = INVALID_SOCKET;
        }
        {
            std::scoped_lock lock(_mu);
            for (auto& c : _clients) {
                if (c->sock != INVALID_SOCKET) {
                    ::shutdown(c->sock, SD_BOTH);
                    ::closesocket(c->sock);
                    c->sock = INVALID_SOCKET;
                }
            }
        }
        if (_acceptThread.joinable()) _acceptThread.join();
        std::vector<std::shared_ptr<Client>> copy;
        {
            std::scoped_lock lock(_mu);
            copy = std::move(_clients);
        }
        for (auto& c : copy) {
            if (c->thread.joinable()) c->thread.join();
        }
        if (_wsa) {
            ::WSACleanup();
            _wsa = false;
        }
    }

private:
    struct Client {
        SOCKET sock = INVALID_SOCKET;
        std::vector<std::string> subs;
        std::thread thread;
        std::mutex sendMu;
    };

    static bool topicMatches(std::string_view filter, std::string_view topic) {
        if (filter == topic) return true;
        if (filter.size() >= 2 && filter.compare(filter.size() - 2, 2, "/#") == 0) {
            return topic.rfind(filter.substr(0, filter.size() - 1), 0) == 0;
        }
        if (filter.size() >= 2 && filter.compare(filter.size() - 2, 2, "/+") == 0) {
            const std::string_view pref = filter.substr(0, filter.size() - 1);
            return topic.rfind(pref, 0) == 0 && topic.find('/', pref.size()) == std::string_view::npos;
        }
        return false;
    }

    static std::vector<uint8_t> buildPublish(std::string_view topic, const std::vector<uint8_t>& payload) {
        const auto rl = ot::social::MqttClient::encodeRemainingLength(2 + topic.size() + payload.size());
        std::vector<uint8_t> pkt;
        pkt.push_back(0x30);
        pkt.insert(pkt.end(), rl.begin(), rl.end());
        pkt.push_back(static_cast<uint8_t>(topic.size() >> 8));
        pkt.push_back(static_cast<uint8_t>(topic.size() & 0xFF));
        pkt.insert(pkt.end(), topic.begin(), topic.end());
        pkt.insert(pkt.end(), payload.begin(), payload.end());
        return pkt;
    }

    static bool sendBytes(Client& c, const std::vector<uint8_t>& data) {
        std::scoped_lock lock(c.sendMu);
        if (c.sock == INVALID_SOCKET) return false;
        std::size_t off = 0;
        while (off < data.size()) {
            const int n = ::send(c.sock, reinterpret_cast<const char*>(data.data() + off),
                                 static_cast<int>(data.size() - off), 0);
            if (n <= 0) return false;
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

    void acceptLoop() {
        while (!_stop.load()) {
            WSAPOLLFD pfd{_listen, POLLRDNORM, 0};
            if (::WSAPoll(&pfd, 1, 50) <= 0) continue;
            SOCKET cs = ::accept(_listen, nullptr, nullptr);
            if (cs == INVALID_SOCKET) continue;
            auto client = std::make_shared<Client>();
            client->sock = cs;
            client->thread = std::thread([this, client] { clientLoop(client); });
            std::scoped_lock lock(_mu);
            _clients.push_back(client);
        }
    }

    void clientLoop(std::shared_ptr<Client> c) {
        auto recvAll = [&](uint8_t* dst, std::size_t n) {
            std::size_t got = 0;
            while (got < n && !_stop.load()) {
                const int r = ::recv(c->sock, reinterpret_cast<char*>(dst + got), static_cast<int>(n - got), 0);
                if (r <= 0) return false;
                got += static_cast<std::size_t>(r);
            }
            return got == n;
        };

        while (!_stop.load()) {
            uint8_t hdr = 0;
            if (!recvAll(&hdr, 1)) break;
            std::size_t rem = 0, mult = 1;
            for (int i = 0; i < 4; ++i) {
                uint8_t b = 0;
                if (!recvAll(&b, 1)) return;
                rem += static_cast<std::size_t>(b & 0x7FU) * mult;
                mult *= 128;
                if ((b & 0x80U) == 0) break;
            }
            std::vector<uint8_t> body(rem);
            if (rem > 0 && !recvAll(body.data(), rem)) break;

            const uint8_t type = static_cast<uint8_t>(hdr >> 4);
            if (type == 1) {   // CONNECT -> CONNACK
                sendBytes(*c, {0x20, 0x02, 0x00, 0x00});
            } else if (type == 12) {   // PINGREQ -> PINGRESP
                sendBytes(*c, {0xD0, 0x00});
            } else if (type == 14) {   // DISCONNECT
                break;
            } else if (type == 8 && rem >= 4) {   // SUBSCRIBE
                const uint16_t pid = static_cast<uint16_t>((body[0] << 8) | body[1]);
                std::size_t pos = 2;
                std::vector<uint8_t> grants;
                std::vector<std::string> addedSubs;
                while (pos + 2 <= rem) {
                    const uint16_t flen = static_cast<uint16_t>((body[pos] << 8) | body[pos + 1]);
                    pos += 2;
                    if (pos + flen + 1 > rem) break;
                    addedSubs.emplace_back(reinterpret_cast<const char*>(body.data() + pos), flen);
                    pos += flen + 1;
                    grants.push_back(0x00);
                }
                {
                    std::scoped_lock lock(_mu);
                    c->subs.insert(c->subs.end(), addedSubs.begin(), addedSubs.end());
                }
                std::vector<uint8_t> suback = {0x90, static_cast<uint8_t>(2 + grants.size()),
                                               static_cast<uint8_t>(pid >> 8), static_cast<uint8_t>(pid & 0xFF)};
                suback.insert(suback.end(), grants.begin(), grants.end());
                sendBytes(*c, suback);

                std::vector<std::pair<std::string, std::vector<uint8_t>>> retainedDeliver;
                {
                    std::scoped_lock lock(_mu);
                    for (const auto& [rt, rp] : _retained) {
                        for (const auto& flt : addedSubs) {
                            if (topicMatches(flt, rt)) {
                                retainedDeliver.emplace_back(rt, rp);
                                break;
                            }
                        }
                    }
                }
                for (const auto& [rt, rp] : retainedDeliver) {
                    sendBytes(*c, buildPublish(rt, rp));
                }
            } else if (type == 3 && rem >= 2) {   // PUBLISH
                const uint16_t tlen = static_cast<uint16_t>((body[0] << 8) | body[1]);
                std::size_t pos = 2;
                if (pos + tlen > rem) continue;
                const std::string topic(reinterpret_cast<const char*>(body.data() + pos), tlen);
                pos += tlen;
                const std::vector<uint8_t> pl(body.begin() + static_cast<std::ptrdiff_t>(pos), body.end());
                const bool retain = (hdr & 0x01) != 0;
                std::vector<std::shared_ptr<Client>> targets;
                {
                    std::scoped_lock lock(_mu);
                    if (retain) _retained[topic] = pl;
                    for (const auto& peer : _clients) {
                        if (peer.get() == c.get()) continue;
                        for (const auto& flt : peer->subs) {
                            if (topicMatches(flt, topic)) {
                                targets.push_back(peer);
                                break;
                            }
                        }
                    }
                }
                const auto wire = buildPublish(topic, pl);
                for (auto& t : targets) sendBytes(*t, wire);
            }
        }
    }

    SOCKET _listen = INVALID_SOCKET;
    bool _wsa = false;
    uint16_t _port = 0;
    std::atomic<bool> _stop{false};
    std::thread _acceptThread;
    std::mutex _mu;
    std::vector<std::shared_ptr<Client>> _clients;
    std::unordered_map<std::string, std::vector<uint8_t>> _retained;
};

void testJamValidationBounds() {
    using namespace ot::social;
    using nlohmann::json;
    EXPECT(detail::validMessageBody("hello", {{"name", "Guest"}}));
    EXPECT(!detail::validMessageBody("state", {{"playing", "yes"}}));
    EXPECT(!detail::validMessageBody("state", {{"q", json::array({42})}}));
    EXPECT(!detail::validMessageBody("req", {{"tr", "{\"durationMs\":18446744073709551615}"}}));
    EXPECT(!detail::validMessageBody("state", {{"members", json::array({false})}}));
    std::unordered_map<std::string, ListenTogetherService::ReplayWindow> replay;
    for (std::size_t i = 0; i < detail::kMaxMembers; ++i)
        EXPECT(detail::acceptReplay(replay, std::to_string(i), 1));
    EXPECT(!detail::acceptReplay(replay, "overflow", 1));
    EXPECT(!detail::acceptReplay(replay, "0", 1));
    EXPECT(detail::acceptReplay(replay, "0", 2));
    const auto oversized = static_cast<std::size_t>((std::numeric_limits<ULONG>::max)()) + 1;
    EXPECT(randomBytes(oversized).empty());
    EXPECT(sha256Bytes(nullptr, oversized).empty());
}

void testMqttTlsPolicyAndFraming() {
    using namespace ot::social;

    EXPECT(MqttClient::isLoopbackHost("127.0.0.1"));
    EXPECT(MqttClient::isLoopbackHost("127.9.8.7"));
    EXPECT(MqttClient::isLoopbackHost("::1"));
    EXPECT(MqttClient::isLoopbackHost("[::1]"));
    EXPECT(MqttClient::isLoopbackHost("localhost"));
    EXPECT(MqttClient::isLoopbackHost("LocalHost."));
    EXPECT(!MqttClient::isLoopbackHost("127.example.com"));
    EXPECT(!MqttClient::isLoopbackHost("localhost.evil.com"));
    EXPECT(!MqttClient::isLoopbackHost("192.168.1.1"));
    EXPECT(!MqttClient::isLoopbackHost("broker.emqx.io"));

    const auto defRemote = MqttClient::parseBrokerSpec("broker.emqx.io");
    EXPECT(!defRemote.rejected && defRemote.tls && defRemote.port == "8883" && !defRemote.loopback);
    const auto mqtts = MqttClient::parseBrokerSpec("mqtts://broker.emqx.io");
    EXPECT(!mqtts.rejected && mqtts.tls && mqtts.port == "8883");
    const auto ssl = MqttClient::parseBrokerSpec("ssl://broker.hivemq.com:8883");
    EXPECT(!ssl.rejected && ssl.tls && ssl.port == "8883");
    const auto plain1883 = MqttClient::parseBrokerSpec("broker.emqx.io:1883");
    EXPECT(plain1883.rejected && !plain1883.tls);
    const auto mqttScheme = MqttClient::parseBrokerSpec("mqtt://broker.emqx.io");
    EXPECT(mqttScheme.rejected && !mqttScheme.tls);
    const auto forcedPlain = MqttClient::parseBrokerSpec("198.51.100.10:8883", false, false);
    EXPECT(forcedPlain.rejected);
    const auto optInPlain = MqttClient::parseBrokerSpec("198.51.100.10:1883", false, true);
    EXPECT(!optInPlain.rejected && !optInPlain.tls);
    const auto localPlain = MqttClient::parseBrokerSpec("127.0.0.1:1883");
    EXPECT(!localPlain.rejected && !localPlain.tls && localPlain.loopback);
    const auto localTls = MqttClient::parseBrokerSpec("127.0.0.1:8883");
    EXPECT(!localTls.rejected && localTls.tls && localTls.loopback);

    // Connect rejects plaintext non-loopback hosts before any DNS/socket activity.
    MqttClient client;
    std::string err;
    MqttClient::ConnectOptions badOpt;
    badOpt.broker = "broker.emqx.io:1883";
    badOpt.clientId = "test_reject";
    EXPECT(!client.connect(badOpt, &err));
    EXPECT(err.find("plaintext") != std::string::npos || err.find("TLS") != std::string::npos);

    // Remaining-length wire codec round-trip & malformed rejection.
    for (std::size_t n : {std::size_t{0}, std::size_t{127}, std::size_t{128}, std::size_t{16383},
                          std::size_t{16384}, std::size_t{2097151}}) {
        const auto enc = MqttClient::encodeRemainingLength(n);
        std::size_t dec = 0, used = 0;
        EXPECT(MqttClient::decodeRemainingLength(enc.data(), enc.size(), dec, used));
        EXPECT_EQ(dec, n);
        EXPECT_EQ(used, enc.size());
    }
    const uint8_t badRl[4] = {0x80, 0x80, 0x80, 0x80};
    std::size_t dec = 0, used = 0;
    EXPECT(!MqttClient::decodeRemainingLength(badRl, sizeof(badRl), dec, used));

    // TLS client connecting to a plaintext loopback broker must fail handshake cleanly.
    LoopbackMqttBroker broker;
    EXPECT(broker.start());
    MqttClient tlsClient;
    MqttClient::ConnectOptions tlsOpt;
    tlsOpt.broker = "127.0.0.1:" + std::to_string(broker.port());
    tlsOpt.clientId = "test_tls_mismatch";
    tlsOpt.useTls = true;
    tlsOpt.timeoutMs = 1500;
    std::string tlsErr;
    EXPECT(!tlsClient.connect(tlsOpt, &tlsErr));
    EXPECT(!tlsClient.connected());
    broker.stop();
}

void testRotationBansAndEcdhDowngradeRejection() {
    using namespace ot::social;
    using nlohmann::json;

    LoopbackMqttBroker broker;
    EXPECT(broker.start());
    const std::string addr = "127.0.0.1:" + std::to_string(broker.port());

    TempDir tmpHost(L"rot-h");
    TempDir tmpGood(L"rot-g");
    TempDir tmpBan(L"rot-b");
    ListenTogetherService host(makeJamPaths(tmpHost.path));
    ListenTogetherService guestGood(makeJamPaths(tmpGood.path));
    ListenTogetherService guestBanned(makeJamPaths(tmpBan.path));
    host.setPreferredBroker(addr);
    guestGood.setPreferredBroker(addr);
    guestBanned.setPreferredBroker(addr);

    // Reject bare 8-hex-char low-entropy room codes.
    EXPECT(!guestGood.joinSession("ABCD1234", "Bob"));
    EXPECT(!guestGood.snapshot().active);

    ot::catalog::Track track;
    track.id = "yt:rot1";
    track.name = "Rotation Track";
    track.durationMs = 180'000;
    EXPECT(host.startHostSession("Host", &track, {}, 1000, true));
    const std::string oldInvite = host.snapshot().inviteLink;

    std::vector<uint8_t> oldRoomId, oldRoomKey;
    std::string oldBroker;
    EXPECT(ListenTogetherService::tryParseInvite(oldInvite, oldRoomId, oldRoomKey, oldBroker));
    const auto oldHash = sha256Bytes(oldRoomId.data(), oldRoomId.size());
    const std::string oldTopicBase = "omnitune/jam/v1/" + hexLower(oldHash.data(), oldHash.size()).substr(0, 24);

    // Attach passive snooper with the OLD room key before rotation.
    MqttClient snooper;
    std::mutex snoopMu;
    std::atomic<bool> sawMove{false};
    json moveBodySeen;
    snooper.setOnMessage([&](std::string_view topic, const uint8_t* wire, std::size_t size) {
        if (topic != oldTopicBase + "/h") return;
        const auto plain = openJamEnvelope(oldRoomKey.data(), topic, wire, size);
        if (!plain) return;
        const json doc = json::parse(*plain, nullptr, false);
        if (doc.is_object() && doc.value("t", std::string{}) == "move" && doc.contains("b")) {
            std::scoped_lock lk(snoopMu);
            moveBodySeen = doc["b"];
            sawMove = true;
        }
    });
    MqttClient::ConnectOptions snoopOpt;
    snoopOpt.broker = addr;
    snoopOpt.clientId = "snoop_old_key";
    EXPECT(snooper.connect(snoopOpt));
    EXPECT(snooper.subscribe(oldTopicBase + "/#"));

    EXPECT(guestGood.joinSession(oldInvite, "GoodGuest"));
    EXPECT(guestBanned.joinSession(oldInvite, "BadGuest"));
    for (int i = 0; i < 60 && host.snapshot().members.size() < 3; ++i) ::Sleep(25);
    EXPECT_EQ(host.snapshot().members.size(), std::size_t{3});

    // Ban one guest, then rotate the room.
    const std::string bannedId = guestBanned.deviceId();
    const std::string goodId = guestGood.deviceId();
    host.removeMember(bannedId);
    ::Sleep(150);

    const std::string newInvite = host.rotateInvite(&track, {}, 5000, true);
    EXPECT(!newInvite.empty() && newInvite != oldInvite);

    for (int i = 0; i < 60 && !sawMove.load(); ++i) ::Sleep(25);
    EXPECT(sawMove.load());
    {
        std::scoped_lock lk(snoopMu);
        EXPECT(!moveBodySeen.contains("invite"));   // Never sealed under old room key.
        EXPECT(moveBodySeen.contains("hpk") && moveBodySeen.contains("handoffs"));
        EXPECT(moveBodySeen["handoffs"].contains(goodId));
        EXPECT(!moveBodySeen["handoffs"].contains(bannedId));
        // A different ECDH keypair cannot decrypt good guest's handoff.
        const auto hpk = base64UrlDecode(moveBodySeen["hpk"].get<std::string>());
        const auto goodSealed = base64UrlDecode(moveBodySeen["handoffs"][goodId].get<std::string>());
        const auto attackerKey = EcdhP256Key::generate();
        EXPECT(hpk && goodSealed && attackerKey);
        if (hpk && goodSealed && attackerKey) {
            const auto badShared = attackerKey->deriveSharedKey(*hpk);
            EXPECT(badShared.has_value());
            EXPECT(!openJamEnvelope(badShared->data(), oldTopicBase + "/h:" + goodId,
                                    goodSealed->data(), goodSealed->size()).has_value());
        }
    }

    // Wait for guestGood to follow the ECDH handoff to the new room.
    for (int i = 0; i < 80 && guestGood.snapshot().inviteLink != newInvite; ++i) ::Sleep(25);
    EXPECT_EQ(guestGood.snapshot().inviteLink, newInvite);

    // Verify bans survive rotation: even if banned device obtains newInvite and sends hello, host rejects it.
    std::vector<uint8_t> newRoomId, newRoomKey;
    std::string newBroker;
    EXPECT(ListenTogetherService::tryParseInvite(newInvite, newRoomId, newRoomKey, newBroker));
    const auto newHash = sha256Bytes(newRoomId.data(), newRoomId.size());
    const std::string newTopicBase = "omnitune/jam/v1/" + hexLower(newHash.data(), newHash.size()).substr(0, 24);
    MqttClient bannedSpoof;
    MqttClient::ConnectOptions bOpt;
    bOpt.broker = addr;
    bOpt.clientId = "banned_rejoin";
    EXPECT(bannedSpoof.connect(bOpt));
    const json helloEnv = {{"v", 1}, {"t", "hello"}, {"d", bannedId}, {"s", uint64_t{999}},
                           {"b", {{"name", "Sneaky"}}}};
    const auto sealedHello = sealJamEnvelope(newRoomKey.data(), newTopicBase + "/g", helloEnv.dump());
    EXPECT(bannedSpoof.publish(newTopicBase + "/g", sealedHello.data(), sealedHello.size(), false));
    ::Sleep(200);
    bool bannedReadmitted = false;
    for (const auto& m : host.snapshot().members) {
        if (m.deviceId == bannedId) bannedReadmitted = true;
    }
    EXPECT(!bannedReadmitted);

    bannedSpoof.disconnect();
    snooper.disconnect();
    guestBanned.leaveSession(false);
    guestGood.leaveSession(false);
    host.leaveSession(false);

    // ECDH-capable guest must reject legacy non-ECDH downgrade `move` envelopes (invite-only without hpk/handoffs).
    TempDir tmpDg(L"rot-dg");
    ListenTogetherService dgGuest(makeJamPaths(tmpDg.path));
    dgGuest.setPreferredBroker(addr);
    const auto legId = randomBytes(12);
    const auto legKey = randomBytes(32);
    const std::string legInvite = ListenTogetherService::formatInvite(legId, legKey, addr);
    const auto legHash = sha256Bytes(legId.data(), legId.size());
    const std::string legBase = "omnitune/jam/v1/" + hexLower(legHash.data(), legHash.size()).substr(0, 24);
    const auto dgId = randomBytes(12);
    const auto dgKey = randomBytes(32);
    const std::string dgInvite = ListenTogetherService::formatInvite(dgId, dgKey, addr);
    const auto dgHash = sha256Bytes(dgId.data(), dgId.size());
    const std::string dgBase = "omnitune/jam/v1/" + hexLower(dgHash.data(), dgHash.size()).substr(0, 24);

    MqttClient fakeHost;
    MqttClient::ConnectOptions fOpt;
    fOpt.broker = addr;
    fOpt.clientId = "fake_downgrade_host";
    std::atomic<bool> sawDowngradeJoin{false};
    fakeHost.setOnMessage([&](std::string_view topic, const uint8_t*, std::size_t) {
        if (topic.rfind(dgBase, 0) == 0) sawDowngradeJoin = true;
    });
    EXPECT(fakeHost.connect(fOpt));
    EXPECT(fakeHost.subscribe(dgBase + "/#"));
    const json stateEnv = {{"v", 1}, {"t", "state"}, {"d", "fakehost001"}, {"s", uint64_t{1}},
                           {"b", {{"hostName", "Fake"}, {"gc", true}, {"posMs", 0}, {"playing", false},
                                  {"away", false}, {"members", json::array()}}}};
    const auto stateWire = sealJamEnvelope(legKey.data(), legBase + "/state", stateEnv.dump());
    EXPECT(fakeHost.publish(legBase + "/state", stateWire.data(), stateWire.size(), true));

    EXPECT(dgGuest.joinSession(legInvite, "EcdhGuest"));
    ::Sleep(200);
    const json dgMove = {{"v", 1}, {"t", "move"}, {"d", "fakehost001"}, {"s", uint64_t{2}},
                         {"b", {{"invite", dgInvite}}}};
    const auto dgWire = sealJamEnvelope(legKey.data(), legBase + "/h", dgMove.dump());
    EXPECT(fakeHost.publish(legBase + "/h", dgWire.data(), dgWire.size(), false));
    ::Sleep(250);
    EXPECT(!sawDowngradeJoin.load());
    EXPECT_EQ(dgGuest.snapshot().inviteLink, legInvite);

    dgGuest.leaveSession(false);
    fakeHost.disconnect();
    broker.stop();
}

void testEnvelopeCryptoInvitesAndReplay() {
    using namespace ot::social;

    const auto key = randomBytes(32);
    const std::string topic = "omnitune/jam/v1/abc/state";
    const auto wire = sealJamEnvelope(key.data(), topic, "{\"hello\":1}");
    EXPECT(wire.size() >= 30);
    EXPECT(wire[0] == 'J' && wire[1] == 1);

    const auto opened = openJamEnvelope(key.data(), topic, wire.data(), wire.size());
    EXPECT(opened.has_value());
    EXPECT_EQ(*opened, std::string("{\"hello\":1}"));
    // Wrong AAD topic or tampered byte must fail GCM authentication tag check
    EXPECT(!openJamEnvelope(key.data(), "wrong/topic", wire.data(), wire.size()).has_value());
    auto tampered = wire;
    tampered[tampered.size() - 1] ^= 0xFF;
    EXPECT(!openJamEnvelope(key.data(), topic, tampered.data(), tampered.size()).has_value());

    const auto blendWire = sealBlendPayload(key.data(), "omnitune/blend/v1/x/p/m", "{\"name\":\"Alex\"}");
    EXPECT(blendWire.size() >= 28);
    EXPECT_EQ(openBlendPayload(key.data(), "omnitune/blend/v1/x/p/m", blendWire.data(), blendWire.size()).value_or(""),
              std::string("{\"name\":\"Alex\"}"));
    EXPECT(!openBlendPayload(key.data(), "wrong/topic", blendWire.data(), blendWire.size()).has_value());

    // Invite round-trip + shadetube:// alias
    const auto rid = randomBytes(12);
    const std::string inv = ListenTogetherService::formatInvite(rid, key, "broker.emqx.io:1883");
    EXPECT(inv.rfind("omnitune://jam/", 0) == 0);
    std::vector<uint8_t> outId, outKey;
    std::string outBroker;
    EXPECT(ListenTogetherService::tryParseInvite(inv, outId, outKey, outBroker));
    EXPECT(outId == rid && outKey == key);
    EXPECT_EQ(outBroker, std::string("broker.emqx.io:1883"));

    std::string legacy = inv;
    legacy.replace(0, 8, "shadetube");
    EXPECT(ListenTogetherService::tryParseInvite(legacy, outId, outKey, outBroker));
    EXPECT(outId == rid && outKey == key);

    // 64-bit sliding anti-replay window
    ListenTogetherService::ReplayWindow rw;
    EXPECT(rw.accept(100));
    EXPECT(!rw.accept(100));
    EXPECT(rw.accept(95));
    EXPECT(!rw.accept(95));
    EXPECT(rw.accept(110));
    EXPECT(!rw.accept(40));   // more than 64 behind top=110
}

void testLoopbackListenTogetherAndResume() {
    using namespace ot::social;

    LoopbackMqttBroker broker;
    EXPECT(broker.start());
    const std::string addr = "127.0.0.1:" + std::to_string(broker.port());

    TempDir tmpHost(L"host");
    TempDir tmpGuest(L"guest");
    const auto hostPaths = makeJamPaths(tmpHost.path);
    const auto guestPaths = makeJamPaths(tmpGuest.path);

    ListenTogetherService host(hostPaths);
    ListenTogetherService guest(guestPaths);
    host.setPreferredBroker(addr);
    guest.setPreferredBroker(addr);

    std::atomic<bool> gotGuestAdd{false};
    std::atomic<bool> gotGuestTransport{false};
    std::string guestAddTitle;
    std::string guestAction;
    host.onGuestAddRequest = [&](const ot::catalog::Track& t, std::string) {
        guestAddTitle = t.name;
        gotGuestAdd = true;
    };
    host.onGuestTransportRequest = [&](std::string act, int64_t) {
        guestAction = std::move(act);
        gotGuestTransport = true;
    };

    std::atomic<bool> gotRemoteState{false};
    std::string receivedTrackTitle;
    int64_t receivedPos = -1;
    guest.onRemoteState = [&](const ot::catalog::Track* tr, const std::vector<ot::catalog::Track>&, int64_t posMs,
                              bool playing, bool) {
        if (tr) receivedTrackTitle = tr->name;
        receivedPos = posMs;
        if (playing) gotRemoteState = true;
    };

    ot::catalog::Track track;
    track.id = "yt:abc";
    track.videoId = "abc";
    track.name = "Starlight Sync";
    track.artists.push_back({"a1", "Host Band"});
    track.durationMs = 210'000;

    EXPECT(host.startHostSession("AliceHost", &track, {}, 42'000, true));
    const auto hSnap = host.snapshot();
    EXPECT(hSnap.active && hSnap.isHost && hSnap.connected);
    EXPECT(!hSnap.inviteLink.empty());
    EXPECT(fs::exists(hostPaths.jamHostDat));

    EXPECT(guest.joinSession(hSnap.inviteLink, "BobGuest"));
    for (int i = 0; i < 60 && !gotRemoteState.load(); ++i) ::Sleep(25);
    EXPECT(gotRemoteState.load());
    EXPECT_EQ(receivedTrackTitle, std::string("Starlight Sync"));
    EXPECT(receivedPos >= 42'000);

    // Wait briefly for ping/pong & hello exchange
    for (int i = 0; i < 40 && host.snapshot().members.size() < 2; ++i) ::Sleep(25);
    EXPECT_EQ(host.snapshot().members.size(), std::size_t{2});

    ot::catalog::Track reqTrack;
    reqTrack.id = "yt:req";
    reqTrack.name = "Guest Choice";
    guest.requestGuestAdd(reqTrack);
    guest.requestGuestTransport("next");
    for (int i = 0; i < 40 && (!gotGuestAdd.load() || !gotGuestTransport.load()); ++i) ::Sleep(25);
    EXPECT(gotGuestAdd.load() && gotGuestTransport.load());
    EXPECT_EQ(guestAddTitle, std::string("Guest Choice"));
    EXPECT_EQ(guestAction, std::string("next"));

    // DPAPI resume window check on fresh service instance
    guest.leaveSession(false);
    host.leaveSession(false); // cleans up DPAPI file
    EXPECT(!fs::exists(hostPaths.jamHostDat));

    // Re-host, leave WITHOUT calling leaveSession cleanup (simulate app crash/restart -> resume works)
    {
        ListenTogetherService hostCrash(hostPaths);
        hostCrash.setPreferredBroker(addr);
        EXPECT(hostCrash.startHostSession("AliceHost", &track, {}, 10'000, false));
        EXPECT(fs::exists(hostPaths.jamHostDat));
    }
    {
        ListenTogetherService resumed(hostPaths);
        resumed.setPreferredBroker(addr);
        EXPECT(resumed.tryResumeSession());
        EXPECT(resumed.snapshot().active && resumed.snapshot().isHost);
        resumed.leaveSession(true);
    }
    broker.stop();
}

void testBlendMatchMixAndLoopbackSync() {
    using namespace ot::social;

    EXPECT_EQ(BlendService::fnvKey("  Midnight Drive|Synth  ").size(), std::size_t{16});
    EXPECT_EQ(BlendService::fnvKey("Midnight Drive|Synth"), BlendService::fnvKey("midnight drive|synth"));

    const int64_t now = 1'760'000'000;
    std::vector<ot::core::HistoryEntry> hAlice;
    for (int i = 0; i < 6; ++i) {
        ot::core::HistoryEntry e;
        e.trackId = "t" + std::to_string(i);
        e.trackName = (i < 2) ? ("Shared Song " + std::to_string(i)) : ("Alice Song " + std::to_string(i));
        e.artistName = (i < 2) ? "Shared Artist" : ("Alice Artist " + std::to_string(i));
        e.startedAtUnix = now - i * 86400;
        e.playedMs = 90'000;
        hAlice.push_back(std::move(e));
    }
    std::vector<ot::core::HistoryEntry> hBob;
    for (int i = 0; i < 6; ++i) {
        ot::core::HistoryEntry e;
        e.trackId = "b" + std::to_string(i);
        e.trackName = (i < 2) ? ("Shared Song " + std::to_string(i)) : ("Bob Song " + std::to_string(i));
        e.artistName = (i < 2) ? "Shared Artist" : ("Bob Artist " + std::to_string(i));
        e.startedAtUnix = now - i * 86400;
        e.playedMs = 90'000;
        hBob.push_back(std::move(e));
    }

    const BlendProfile pAlice = BlendService::makeProfile(hAlice, {}, now, "alice111", "Alice");
    const BlendProfile pBob = BlendService::makeProfile(hBob, {}, now, "bob22222", "Bob");
    EXPECT(pAlice.usable() && pBob.usable());

    const BlendMix mix = BlendService::buildMix({pAlice, pBob});
    EXPECT_EQ(mix.sharedCount, 2);
    EXPECT(mix.matchPercent > 0 && mix.matchPercent <= 100);
    EXPECT_EQ(mix.rows.size(), std::size_t{10});   // 2 shared + 4 unique Alice + 4 unique Bob
    EXPECT_EQ(mix.rows[0].fromMembers.size(), std::size_t{2});   // shared rows come first

    // Live loopback encrypted MQTT Blend exchange + DPAPI persistence
    LoopbackMqttBroker broker;
    EXPECT(broker.start());
    const std::string addr = "127.0.0.1:" + std::to_string(broker.port());

    TempDir tmpA(L"blA");
    TempDir tmpB(L"blB");
    const fs::path blendsA = tmpA.path / L"blends.dat";
    const fs::path blendsB = tmpB.path / L"blends.dat";

    BlendService blendA(blendsA);
    BlendService blendB(blendsB);
    blendA.setDefaultBroker(addr);
    blendB.setDefaultBroker(addr);

    const BlendRecord recA = blendA.createBlend(pAlice, 200);
    EXPECT(!recA.link.empty());
    EXPECT(fs::exists(blendsA));

    const auto recB = blendB.joinOrSyncInvite(recA.link, pBob, 350);
    EXPECT(recB.has_value());
    EXPECT_EQ(recB->others.size(), std::size_t{1});
    EXPECT_EQ(recB->others[0].name, std::string("Alice"));

    // Reload DPAPI blends.dat into fresh BlendService instance
    BlendService reloaded(blendsB);
    EXPECT_EQ(reloaded.blends().size(), std::size_t{1});
    EXPECT(reloaded.leaveBlend(recA.id));
    EXPECT_EQ(reloaded.blends().size(), std::size_t{0});

    broker.stop();
}

} // namespace

int main() {
    testJamValidationBounds();
    {
        ot::social::ListenTogetherService svc(ot::social::JamStoragePaths{});
        EXPECT_EQ(svc.myName(), std::string("Listener"));
    }
    testMqttTlsPolicyAndFraming();
    testEnvelopeCryptoInvitesAndReplay();
    testLoopbackListenTogetherAndResume();
    testRotationBansAndEcdhDowngradeRejection();
    testBlendMatchMixAndLoopbackSync();
    return ottest::report("social_test");
}
