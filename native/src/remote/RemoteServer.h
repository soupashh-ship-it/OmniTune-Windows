#pragma once
// Phone remote control LAN TCP server: WinSock2 IPv4 non-blocking WSAPoll loop, loopback UDP wake socket,
// HTTP/1.1 keep-alive + pipelining, continuous SSE /api/events streaming, backlog/idle/timeout enforcement,
// and paired-device disconnection.
#include "core/NetworkAdapters.h"
#include "remote/RemoteApi.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ot::remote {

class Server {
public:
    struct Options {
        std::string bindAddress = "127.0.0.1";
        uint16_t port = 48484;
        int portAttempts = 10;
        std::size_t maxConnections = 32;
        std::size_t maxStreams = 8;
        int requestTimeoutMs = 10'000;
        int idleTimeoutMs = 30'000;
        int replyTimeoutMs = 25'000;
        int tickMs = 1000;
        int heartbeatMs = 15'000;
        std::size_t maxStreamBacklog = 512 * 1024;
        Limits limits;
    };

    explicit Server(Router& router);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool start(const Options& options, std::string* error = nullptr, bool* inUse = nullptr);
    void stop();
    bool running() const noexcept { return _running.load(); }
    uint16_t port() const noexcept { return _port.load(); }

    void broadcast(const std::string& event, std::string data);
    std::string latest(const std::string& event) const;
    void dropDevice(const std::string& deviceId);
    std::size_t streamCount() const noexcept { return _streams.load(); }
    std::vector<std::string> streamDevices() const;

    std::function<void()> onTick;
    std::function<void()> onStreamsChanged;

private:
    struct Shared;
    struct Conn;

    void run();
    void processOutbox(int64_t now);
    void processInput(Conn& c, int64_t now);
    void dispatch(Conn& c, Request req, int64_t now);
    void write(Conn& c, std::string data);
    void flush(Conn& c);
    void closeConn(Conn& c);
    void streamsChanged();

    Router& _router;
    Options _opt;
    mutable std::mutex _sharedMu;
    std::shared_ptr<Shared> _shared;
    std::thread _thread;
    std::atomic<bool> _running{false};
    std::atomic<uint16_t> _port{0};
    std::atomic<std::size_t> _streams{0};
    std::uintptr_t _listen = ~std::uintptr_t{0};
    std::uintptr_t _wake = ~std::uintptr_t{0};
    bool _wsa = false;
    std::vector<std::unique_ptr<Conn>> _conns;
    uint64_t _nextId = 1;
};

} // namespace ot::remote
