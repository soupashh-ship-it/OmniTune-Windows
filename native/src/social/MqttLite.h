#pragma once
// Lightweight MQTT 3.1.1 over TCP client using WinSock2: CONNECT (with binary Last Will),
// SUBSCRIBE (QoS 0), PUBLISH (with RETAIN flag and binary payload), PINGREQ keep-alive, and DISCONNECT.

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::social {

class MqttClient {
public:
    struct ConnectOptions {
        std::string broker;      // "host" or "host:port" (defaults to 1883)
        std::string clientId;
        std::string willTopic;
        std::vector<uint8_t> willPayload;
        bool willRetain = false;
        int keepAliveSec = 30;
        int timeoutMs = 5000;
    };

    using MessageHandler = std::function<void(std::string_view topic, const uint8_t* payload, std::size_t size)>;

    MqttClient() = default;
    ~MqttClient();
    MqttClient(const MqttClient&) = delete;
    MqttClient& operator=(const MqttClient&) = delete;

    void setOnMessage(MessageHandler cb);
    bool connect(const ConnectOptions& opt, std::string* errorOut = nullptr);
    bool subscribe(std::string_view topicFilter);
    bool publish(std::string_view topic, const uint8_t* payload, std::size_t size, bool retain = false);
    void disconnect();
    bool connected() const noexcept { return _connected.load(); }

    // Wire codecs exposed for unit verification.
    static std::vector<uint8_t> encodeRemainingLength(std::size_t len);
    static bool decodeRemainingLength(const uint8_t* data, std::size_t avail, std::size_t& valueOut,
                                      std::size_t& bytesUsed);

private:
    bool sendPacket(const std::vector<uint8_t>& pkt);
    void readerLoop(std::uintptr_t sock, int keepAliveSec);

    std::uintptr_t _sock = ~std::uintptr_t{0};
    bool _wsa = false;
    std::atomic<bool> _connected{false};
    std::atomic<bool> _stopping{false};
    std::atomic<uint16_t> _packetId{1};
    std::mutex _sendMu;
    std::mutex _cbMu;
    MessageHandler _onMessage;
    std::thread _reader;
};

} // namespace ot::social
