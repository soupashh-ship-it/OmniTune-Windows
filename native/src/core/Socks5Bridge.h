#pragma once
// Localhost loopback HTTP-to-SOCKS5 proxy bridge so WinHTTP (which only speaks HTTP/CERN proxies natively)
// transparently tunnels HTTPS CONNECT and plain HTTP traffic through a configured SOCKS5 server (RFC 1928/1929).

#include <cstdint>
#include <string>
#include <utility>

namespace ot::core {

class Socks5Bridge {
public:
    static Socks5Bridge& get();

    // Ensures a loopback HTTP proxy is listening and forwarding to host:port (with optional RFC 1929 credentials).
    // Returns "127.0.0.1:<localPort>" on success, or empty string on failure.
    std::string ensureEndpoint(const std::string& host, int port, const std::string& user, const std::string& password);
    // Atomically returns {endpoint, proxyAuthToken} under the bridge lock.
    std::pair<std::string, std::string> ensureEndpointWithToken(const std::string& host, int port,
                                                                const std::string& user, const std::string& password);

    // Returns the per-session random loopback Proxy-Authorization token required by the bridge.
    std::string proxyAuthToken() const;

    // Stops the listener if running (safe to call repeatedly).
    void stop();

    // Validates a host[:port] authority (exposed for unit tests).
    static bool isValidAuthority(std::string_view authority, std::string& host, int& port, int defaultPort);

private:
    Socks5Bridge() = default;
    ~Socks5Bridge();
    Socks5Bridge(const Socks5Bridge&) = delete;
    Socks5Bridge& operator=(const Socks5Bridge&) = delete;
};

} // namespace ot::core
