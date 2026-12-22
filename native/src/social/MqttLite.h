#pragma once
// Lightweight MQTT 3.1.1 over TLS (Schannel, default port 8883) or loopback TCP client using WinSock2:
// CONNECT (with binary Last Will), SUBSCRIBE (QoS 0), PUBLISH (with RETAIN flag and binary payload),
// PINGREQ keep-alive, and DISCONNECT.
// Plaintext connections to non-loopback hosts are rejected unless allowInsecurePlaintext is explicitly set.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ot::social {

class MqttClient {
public:
    struct ConnectOptions {
        std::string broker;      // "host" or "host:port" (defaults to TLS port 8883; supports mqtts://, ssl://, mqtt://, tcp://)
        std::string clientId;
        std::string willTopic;
        std::vector<uint8_t> willPayload;
        bool willRetain = false;
        int keepAliveSec = 30;
        int timeoutMs = 5000;
        std::optional<bool> useTls;          // unset = auto (default TLS 8883; loopback non-8883 => plaintext)
        bool allowInsecurePlaintext = false; // explicit opt-in for non-loopback plaintext unit tests only
        std::string tlsServerName;           // optional SNI / cert hostname override when connecting to a pinned IP
    };

    struct BrokerSpec {
        std::string host;
        std::string port;
        bool tls = true;
        bool loopback = false;
        bool rejected = false;
        std::string error;
    };

    using MessageHandler = std::function<void(std::string_view topic, const uint8_t* payload, std::size_t size)>;

    MqttClient();
    ~MqttClient();
    MqttClient(const MqttClient&) = delete;
    MqttClient& operator=(const MqttClient&) = delete;

    void setOnMessage(MessageHandler cb);
    bool connect(const ConnectOptions& opt, std::string* errorOut = nullptr);
    bool subscribe(std::string_view topicFilter);
    bool publish(std::string_view topic, const uint8_t* payload, std::size_t size, bool retain = false);
    void disconnect();
    bool connected() const noexcept { return _connected.load(); }

    // Wire codecs & transport policy helpers exposed for unit verification.
    static bool isLoopbackHost(std::string_view host);
    static BrokerSpec parseBrokerSpec(std::string_view broker,
                                      std::optional<bool> explicitTls = std::nullopt,
                                      bool allowInsecurePlaintext = false);
    static std::vector<uint8_t> encodeRemainingLength(std::size_t len);
    static bool decodeRemainingLength(const uint8_t* data, std::size_t avail, std::size_t& valueOut,
                                      std::size_t& bytesUsed);

private:
    struct TlsState;

    bool sendPacket(const std::vector<uint8_t>& pkt);
    void readerLoop(std::uintptr_t sock, int keepAliveSec);

    std::uintptr_t _sock = ~std::uintptr_t{0};
    std::unique_ptr<TlsState> _tls;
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
