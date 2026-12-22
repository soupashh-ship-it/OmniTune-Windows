#pragma once
// Token-gated LAN HTTP/1.1 byte-range media server for Chromecast / DLNA / Sonos renderers:
// publishes local audio files (HTTP 206 byte ranges + DLNA streaming headers), Media Foundation 16-bit WAV
// transcodes when legacy UPnP renderers reject original codecs, and SSRF-checked remote URL proxies.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ot::cast {

class CastMediaServer {
public:
    CastMediaServer() = default;
    ~CastMediaServer();
    CastMediaServer(const CastMediaServer&) = delete;
    CastMediaServer& operator=(const CastMediaServer&) = delete;

    bool start(std::string_view targetDeviceIp = {}, uint16_t preferredPort = 49100);
    void stop();
    void retireItems();
    bool running() const noexcept { return _state && _state->running.load(); }
    std::string hostIp() const;
    uint16_t port() const noexcept { return _port.load(); }

    std::string publishFile(const std::filesystem::path& localPath, std::string_view mime, std::string_view ext);
    bool publishTranscodedWav(const std::filesystem::path& sourcePath, const std::filesystem::path& wavCachePath,
                              std::string* urlOut, std::string* error = nullptr);
    std::string publishRemoteProxy(std::string_view remoteUrl, std::string_view mime, std::string_view ext);

private:
    struct PublishedItem {
        std::filesystem::path localPath;
        std::string remoteUrl;
        std::string contentType;
        bool isLocal = false;
        bool isTranscodedWav = false;
    };

    struct SharedState {
        std::atomic<bool> running{false};
        mutable std::mutex mutex;
        std::string token;
        std::string hostIp;
        static constexpr std::size_t kMaxPublishedItems = 4;
        std::unordered_map<std::string, PublishedItem> items;
        std::vector<std::string> itemOrder;
        std::unordered_set<std::uintptr_t> clientSockets;
        std::atomic<int> activeClients{0};
    };

    void acceptLoop();
    static void handleClient(std::shared_ptr<SharedState> state, std::uintptr_t clientSock);

    std::shared_ptr<SharedState> _state = std::make_shared<SharedState>();
    std::atomic<uint16_t> _port{0};
    std::atomic<int64_t> _nextId{1};
    std::uintptr_t _listen = ~std::uintptr_t{0};
    bool _wsa = false;
    std::thread _acceptThread;
};

} // namespace ot::cast
