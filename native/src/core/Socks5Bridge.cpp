#include "core/Socks5Bridge.h"

#include "core/Log.h"
#include "core/Util.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace ot::core {

namespace {

using Clock = std::chrono::steady_clock;

constexpr size_t kMaxHttpHead = 64 * 1024;
constexpr int kMaxConcurrentClients = 64;
constexpr int kConnectTimeoutMs = 10'000;
constexpr int kRelayIdleMs = 60'000;

struct UpstreamConfig {
    std::string host;
    int port = 0;
    std::string user;
    std::string password;
    std::string localAuthToken;

    bool matchesUpstream(const UpstreamConfig& o) const {
        return host == o.host && port == o.port && user == o.user && password == o.password;
    }
};

std::string randomHexToken(size_t bytes) {
    std::vector<uint8_t> raw(bytes);
    if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, raw.data(), static_cast<ULONG>(raw.size()),
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        return {};
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (uint8_t b : raw) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0xF]);
    }
    ::SecureZeroMemory(raw.data(), raw.size());
    return out;
}

std::string base64Encode(std::string_view input) {
    static constexpr char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    for (size_t i = 0; i < input.size(); i += 3) {
        const uint32_t a = static_cast<unsigned char>(input[i]);
        const uint32_t b = i + 1 < input.size() ? static_cast<unsigned char>(input[i + 1]) : 0;
        const uint32_t c = i + 2 < input.size() ? static_cast<unsigned char>(input[i + 2]) : 0;
        const uint32_t word = (a << 16) | (b << 8) | c;
        out.push_back(kAlpha[(word >> 18) & 63]);
        out.push_back(kAlpha[(word >> 12) & 63]);
        out.push_back(i + 1 < input.size() ? kAlpha[(word >> 6) & 63] : '=');
        out.push_back(i + 2 < input.size() ? kAlpha[word & 63] : '=');
    }
    return out;
}

bool constTimeEq(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

std::string_view trimSpaces(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool verifyProxyAuthorization(std::string_view head, size_t lineEnd, size_t headEnd, const std::string& token) {
    if (token.empty()) return false;
    const std::string expectedBasic = "Basic " + base64Encode("ot:" + token);
    const std::string expectedBearer = "Bearer " + token;
    size_t pos = lineEnd + 2;
    while (pos < headEnd) {
        const size_t next = head.find("\r\n", pos);
        if (next == std::string_view::npos || next > headEnd) break;
        const std::string_view hline = head.substr(pos, next - pos);
        pos = next + 2;
        if (hline.size() <= 20 || _strnicmp(hline.data(), "proxy-authorization:", 20) != 0) continue;
        const std::string_view value = trimSpaces(hline.substr(20));
        if (value.size() > 6 && _strnicmp(value.data(), "basic ", 6) == 0) {
            if (constTimeEq(value.substr(6), std::string_view(expectedBasic).substr(6))) return true;
        } else if (value.size() > 7 && _strnicmp(value.data(), "bearer ", 7) == 0) {
            if (constTimeEq(value.substr(7), std::string_view(expectedBearer).substr(7))) return true;
        }
    }
    return false;
}

struct UniqueSocket {
    SOCKET s = INVALID_SOCKET;
    UniqueSocket() = default;
    explicit UniqueSocket(SOCKET v) : s(v) {}
    UniqueSocket(UniqueSocket&& o) noexcept : s(std::exchange(o.s, INVALID_SOCKET)) {}
    UniqueSocket& operator=(UniqueSocket&& o) noexcept {
        if (this != &o) {
            reset();
            s = std::exchange(o.s, INVALID_SOCKET);
        }
        return *this;
    }
    ~UniqueSocket() { reset(); }
    void reset() {
        if (s != INVALID_SOCKET) {
            ::closesocket(s);
            s = INVALID_SOCKET;
        }
    }
    explicit operator bool() const { return s != INVALID_SOCKET; }
};

struct BridgeState {
    std::mutex lifecycleMutex;
    std::mutex mutex;
    UpstreamConfig config;
    std::shared_ptr<UniqueSocket> listener;
    int localPort = 0;
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> activeClients = std::make_shared<std::atomic<int>>(0);
    std::thread acceptThread;
};

BridgeState& bridgeState() {
    static BridgeState s;
    return s;
}

bool ensureWinsock() {
    static const bool ok = [] {
        WSADATA d{};
        return ::WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
}

int waitReady(SOCKET s, bool write, Clock::time_point deadline) {
    for (;;) {
        const auto leftMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (leftMs <= 0) return 0;
        fd_set fds, ex;
        FD_ZERO(&fds);
        FD_ZERO(&ex);
        FD_SET(s, &fds);
        FD_SET(s, &ex);
        timeval tv{static_cast<long>(leftMs / 1000), static_cast<long>((leftMs % 1000) * 1000)};
        const int r = ::select(0, write ? nullptr : &fds, write ? &fds : nullptr, &ex, &tv);
        if (r > 0) return 1;
        if (r < 0) return -1;
    }
}

bool sendAll(SOCKET s, const void* data, size_t len, Clock::time_point deadline) {
    const char* p = static_cast<const char*>(data);
    while (len > 0) {
        if (waitReady(s, true, deadline) != 1) return false;
        const int n = ::send(s, p, static_cast<int>((std::min<size_t>)(len, 65536)), 0);
        if (n == SOCKET_ERROR) {
            if (::WSAGetLastError() == WSAEWOULDBLOCK) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

int recvSome(SOCKET s, void* buf, size_t len, Clock::time_point deadline) {
    for (;;) {
        if (waitReady(s, false, deadline) != 1) return -1;
        const int n = ::recv(s, static_cast<char*>(buf), static_cast<int>(len), 0);
        if (n >= 0) return n;
        if (::WSAGetLastError() != WSAEWOULDBLOCK) return -1;
    }
}

bool recvExact(SOCKET s, void* buf, size_t len, Clock::time_point deadline) {
    auto* p = static_cast<char*>(buf);
    while (len > 0) {
        const int n = recvSome(s, p, len, deadline);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

UniqueSocket connectTcp(const std::string& host, int port, Clock::time_point deadline) {
    ADDRINFOW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    ADDRINFOW* res = nullptr;
    const std::wstring wHost = toWide(host);
    const std::wstring wPort = std::to_wstring(port);
    if (::GetAddrInfoW(wHost.c_str(), wPort.c_str(), &hints, &res) != 0 || !res) return {};

    UniqueSocket chosen;
    for (const ADDRINFOW* a = res; a; a = a->ai_next) {
        UniqueSocket s(::WSASocketW(a->ai_family, a->ai_socktype, a->ai_protocol, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT));
        if (!s) continue;
        u_long nb = 1;
        ::ioctlsocket(s.s, FIONBIO, &nb);
        const int rc = ::connect(s.s, a->ai_addr, static_cast<int>(a->ai_addrlen));
        if (rc == SOCKET_ERROR && ::WSAGetLastError() != WSAEWOULDBLOCK) continue;
        if (waitReady(s.s, true, deadline) == 1) {
            int err = 0;
            int errLen = sizeof(err);
            if (::getsockopt(s.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &errLen) == 0 && err == 0) {
                chosen = std::move(s);
                break;
            }
        }
    }
    ::FreeAddrInfoW(res);
    return chosen;
}

bool socks5Handshake(SOCKET upstream, const UpstreamConfig& cfg, const std::string& targetHost, int targetPort,
                     Clock::time_point deadline) {
    const bool useAuth = !cfg.user.empty();
    if (cfg.user.size() > 255 || cfg.password.size() > 255 || targetHost.empty() || targetHost.size() > 255 ||
        targetPort <= 0 || targetPort > 65535) {
        return false;
    }

    // 1. Greeting
    uint8_t greet[4]{0x05, static_cast<uint8_t>(useAuth ? 2 : 1), 0x00, 0x02};
    if (!sendAll(upstream, greet, useAuth ? 4 : 3, deadline)) return false;
    uint8_t choice[2]{};
    if (!recvExact(upstream, choice, 2, deadline) || choice[0] != 0x05) return false;

    // 2. Optional RFC 1929 username/password auth
    if (choice[1] == 0x02) {
        if (!useAuth) return false;
        std::vector<uint8_t> auth;
        auth.reserve(3 + cfg.user.size() + cfg.password.size());
        auth.push_back(0x01);
        auth.push_back(static_cast<uint8_t>(cfg.user.size()));
        auth.insert(auth.end(), cfg.user.begin(), cfg.user.end());
        auth.push_back(static_cast<uint8_t>(cfg.password.size()));
        auth.insert(auth.end(), cfg.password.begin(), cfg.password.end());
        const bool sent = sendAll(upstream, auth.data(), auth.size(), deadline);
        if (!auth.empty()) ::SecureZeroMemory(auth.data(), auth.size());
        if (!sent) return false;
        uint8_t authReply[2]{};
        if (!recvExact(upstream, authReply, 2, deadline) || authReply[1] != 0x00) return false;
    } else if (choice[1] != 0x00) {
        return false;
    }

    // 3. CONNECT command (prefer IPv4/IPv6 literal when applicable, else DOMAINNAME to avoid local DNS leak)
    std::vector<uint8_t> req;
    req.push_back(0x05);
    req.push_back(0x01); // CONNECT
    req.push_back(0x00); // RSV
    IN_ADDR v4{};
    IN6_ADDR v6{};
    if (::inet_pton(AF_INET, targetHost.c_str(), &v4) == 1) {
        req.push_back(0x01);
        const auto* b = reinterpret_cast<const uint8_t*>(&v4);
        req.insert(req.end(), b, b + 4);
    } else if (::inet_pton(AF_INET6, targetHost.c_str(), &v6) == 1) {
        req.push_back(0x04);
        const auto* b = reinterpret_cast<const uint8_t*>(&v6);
        req.insert(req.end(), b, b + 16);
    } else {
        req.push_back(0x03);
        req.push_back(static_cast<uint8_t>(targetHost.size()));
        req.insert(req.end(), targetHost.begin(), targetHost.end());
    }
    req.push_back(static_cast<uint8_t>((targetPort >> 8) & 0xFF));
    req.push_back(static_cast<uint8_t>(targetPort & 0xFF));
    if (!sendAll(upstream, req.data(), req.size(), deadline)) return false;

    // 4. Reply header + bound address
    uint8_t rep[4]{};
    if (!recvExact(upstream, rep, 4, deadline) || rep[0] != 0x05 || rep[1] != 0x00) return false;
    size_t skip = 0;
    if (rep[3] == 0x01) skip = 4 + 2;
    else if (rep[3] == 0x04) skip = 16 + 2;
    else if (rep[3] == 0x03) {
        uint8_t dlen = 0;
        if (!recvExact(upstream, &dlen, 1, deadline)) return false;
        skip = static_cast<size_t>(dlen) + 2;
    } else {
        return false;
    }
    std::vector<uint8_t> trash(skip);
    return recvExact(upstream, trash.data(), trash.size(), deadline);
}

bool parsePortStrict(std::string_view s, int& portOut) {
    if (s.empty() || s.size() > 5) return false;
    int p = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        p = p * 10 + (c - '0');
        if (p > 65535) return false;
    }
    if (p <= 0) return false;
    portOut = p;
    return true;
}

bool parseAuthority(std::string_view authority, std::string& host, int& port, int defaultPort) {
    host.clear();
    port = defaultPort;
    if (authority.empty()) return false;
    for (unsigned char c : authority) {
        if (c <= 0x20 || c >= 0x7F || c == '@' || c == '/' || c == '\\' || c == '?' || c == '#') return false;
    }
    if (authority.front() == '[') {
        const size_t close = authority.find(']');
        if (close == std::string_view::npos || close <= 1) return false;
        const std::string_view inner = authority.substr(1, close - 1);
        if (inner.find('[') != std::string_view::npos || inner.find(']') != std::string_view::npos) return false;
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') return false;
            if (!parsePortStrict(authority.substr(close + 2), port)) return false;
        }
        std::string tmp(inner);
        IN6_ADDR addr6{};
        if (::InetPtonA(AF_INET6, tmp.c_str(), &addr6) != 1) return false;
        host = std::move(tmp);
        return true;
    }
    if (authority.find('[') != std::string_view::npos || authority.find(']') != std::string_view::npos) return false;
    const size_t colon = authority.rfind(':');
    if (colon != std::string_view::npos) {
        if (authority.find(':') != colon) return false;
        const std::string_view h = authority.substr(0, colon);
        if (h.empty() || !parsePortStrict(authority.substr(colon + 1), port)) return false;
        host.assign(h);
        return true;
    }
    host.assign(authority);
    return !host.empty();
}

void relayBidirectional(SOCKET a, SOCKET b, std::atomic<bool>& stop) {
    char buf[16384];
    bool aOpen = true, bOpen = true;
    auto lastActive = Clock::now();
    while (!stop.load(std::memory_order_relaxed) && (aOpen || bOpen)) {
        if (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastActive).count() > kRelayIdleMs) break;
        fd_set rd;
        FD_ZERO(&rd);
        if (aOpen) FD_SET(a, &rd);
        if (bOpen) FD_SET(b, &rd);
        timeval tv{0, 250'000};
        const int r = ::select(0, &rd, nullptr, nullptr, &tv);
        if (r < 0) break;
        if (r == 0) continue;

        auto forward = [&](SOCKET src, SOCKET dst, bool& srcOpen) {
            const int n = ::recv(src, buf, sizeof(buf), 0);
            if (n <= 0) {
                srcOpen = false;
                ::shutdown(dst, SD_SEND);
                return;
            }
            lastActive = Clock::now();
            if (!sendAll(dst, buf, static_cast<size_t>(n), Clock::now() + std::chrono::milliseconds(10'000))) {
                aOpen = bOpen = false;
            }
        };
        if (aOpen && FD_ISSET(a, &rd)) forward(a, b, aOpen);
        if (bOpen && FD_ISSET(b, &rd)) forward(b, a, bOpen);
    }
}

void handleClient(SOCKET rawClient, UpstreamConfig cfg, std::shared_ptr<std::atomic<bool>> stopFlag,
                  std::shared_ptr<std::atomic<int>> activeClients) {
    UniqueSocket client(rawClient);
    struct ClientGuard {
        std::shared_ptr<std::atomic<int>> counter;
        ~ClientGuard() { counter->fetch_sub(1, std::memory_order_relaxed); }
    } guard{std::move(activeClients)};

    u_long nb = 1;
    ::ioctlsocket(client.s, FIONBIO, &nb);
    const auto deadline = Clock::now() + std::chrono::milliseconds(kConnectTimeoutMs);

    std::string head;
    char chunk[4096];
    size_t headEnd = std::string::npos;
    while (headEnd == std::string::npos) {
        if (head.size() > kMaxHttpHead) return;
        const int n = recvSome(client.s, chunk, sizeof(chunk), deadline);
        if (n <= 0) return;
        head.append(chunk, static_cast<size_t>(n));
        headEnd = head.find("\r\n\r\n");
    }
    const size_t bodyOffset = headEnd + 4;
    const size_t lineEnd = head.find("\r\n");
    if (lineEnd == std::string::npos) return;
    const std::string_view reqLine(head.data(), lineEnd);
    const size_t sp1 = reqLine.find(' ');
    if (sp1 == std::string_view::npos) return;
    const size_t sp2 = reqLine.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) return;

    const std::string_view method = reqLine.substr(0, sp1);
    const std::string_view target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::string_view version = reqLine.substr(sp2 + 1);

    if (!verifyProxyAuthorization(head, lineEnd, headEnd, cfg.localAuthToken)) {
        const char authReq[] =
            "HTTP/1.1 407 Proxy Authentication Required\r\n"
            "Proxy-Authenticate: Basic realm=\"OmniTune\"\r\n"
            "Content-Length: 0\r\nConnection: close\r\n\r\n";
        (void)sendAll(client.s, authReq, sizeof(authReq) - 1, Clock::now() + std::chrono::milliseconds(3000));
        return;
    }

    std::string dstHost;
    int dstPort = 0;
    std::string rewritten;
    bool isConnect = (method == "CONNECT");
    if (isConnect) {
        if (!parseAuthority(target, dstHost, dstPort, 443)) return;
    } else {
        // Plain HTTP proxy request uses absolute URI: http://host[:port]/path
        std::string_view rest = target;
        if (rest.starts_with("http://") || rest.starts_with("HTTP://")) rest.remove_prefix(7);
        else return;
        const size_t slash = rest.find('/');
        const std::string_view authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
        const std::string_view path = slash == std::string_view::npos ? std::string_view("/") : rest.substr(slash);
        if (!parseAuthority(authority, dstHost, dstPort, 80)) return;
        rewritten.reserve(head.size());
        rewritten.append(method).push_back(' ');
        rewritten.append(path).push_back(' ');
        rewritten.append(version).append("\r\n");
        // Strip Proxy-Connection and Proxy-Authorization headers when forwarding to origin.
        size_t pos = lineEnd + 2;
        while (pos < headEnd) {
            const size_t next = head.find("\r\n", pos);
            if (next == std::string::npos || next > headEnd) break;
            const std::string_view hline(head.data() + pos, next - pos);
            const bool stripConn = hline.size() >= 17 && _strnicmp(hline.data(), "proxy-connection:", 17) == 0;
            const bool stripAuth = hline.size() >= 20 && _strnicmp(hline.data(), "proxy-authorization:", 20) == 0;
            if (!stripConn && !stripAuth) {
                rewritten.append(hline).append("\r\n");
            }
            pos = next + 2;
        }
        rewritten.append("\r\n");
        if (bodyOffset < head.size()) rewritten.append(head.data() + bodyOffset, head.size() - bodyOffset);
    }

    UniqueSocket upstream = connectTcp(cfg.host, cfg.port, deadline);
    if (!upstream || !socks5Handshake(upstream.s, cfg, dstHost, dstPort, deadline)) {
        const char fail[] = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        (void)sendAll(client.s, fail, sizeof(fail) - 1, Clock::now() + std::chrono::milliseconds(3000));
        return;
    }

    if (isConnect) {
        const char ok[] = "HTTP/1.1 200 Connection Established\r\n\r\n";
        if (!sendAll(client.s, ok, sizeof(ok) - 1, deadline)) return;
        if (bodyOffset < head.size()) {
            if (!sendAll(upstream.s, head.data() + bodyOffset, head.size() - bodyOffset, deadline)) return;
        }
    } else {
        if (!sendAll(upstream.s, rewritten.data(), rewritten.size(), deadline)) return;
    }

    relayBidirectional(client.s, upstream.s, *stopFlag);
}

} // namespace

Socks5Bridge& Socks5Bridge::get() {
    static Socks5Bridge instance;
    return instance;
}

Socks5Bridge::~Socks5Bridge() {
    // Avoid blocking in std::thread::join() during Windows static teardown / loader lock.
    // The accept thread holds a shared_ptr to the listener socket so it cannot be recycled early.
    BridgeState& s = bridgeState();
    std::shared_ptr<UniqueSocket> listener;
    {
        std::lock_guard lock(s.mutex);
        if (s.stop) s.stop->store(true, std::memory_order_release);
        listener = std::exchange(s.listener, nullptr);
        s.localPort = 0;
        if (s.acceptThread.joinable()) s.acceptThread.detach();
    }
    if (listener && listener->s != INVALID_SOCKET) ::shutdown(listener->s, SD_BOTH);
}

namespace {
void stopLocked(BridgeState& s) {
    std::shared_ptr<UniqueSocket> listener;
    std::thread toJoin;
    {
        std::lock_guard lock(s.mutex);
        if (!s.listener && !s.acceptThread.joinable()) return;
        if (s.stop) s.stop->store(true, std::memory_order_release);
        listener = std::exchange(s.listener, nullptr);
        s.localPort = 0;
        if (!s.config.localAuthToken.empty()) {
            ::SecureZeroMemory(s.config.localAuthToken.data(), s.config.localAuthToken.size());
            s.config.localAuthToken.clear();
        }
        if (!s.config.password.empty()) {
            ::SecureZeroMemory(s.config.password.data(), s.config.password.size());
            s.config.password.clear();
        }
        if (!s.config.user.empty()) {
            ::SecureZeroMemory(s.config.user.data(), s.config.user.size());
            s.config.user.clear();
        }
        toJoin = std::move(s.acceptThread);
    }
    if (listener && listener->s != INVALID_SOCKET) ::shutdown(listener->s, SD_BOTH);
    if (toJoin.joinable()) toJoin.join();
    // Listener closes only after acceptThread has joined (or on thread exit if detached in dtor).
    listener.reset();
}
} // namespace

std::string Socks5Bridge::proxyAuthToken() const {
    BridgeState& s = bridgeState();
    std::lock_guard lock(s.mutex);
    return s.config.localAuthToken;
}

bool Socks5Bridge::isValidAuthority(std::string_view authority, std::string& host, int& port, int defaultPort) {
    return parseAuthority(authority, host, port, defaultPort);
}

std::string Socks5Bridge::ensureEndpoint(const std::string& host, int port,
                                         const std::string& user, const std::string& password) {
    return ensureEndpointWithToken(host, port, user, password).first;
}

std::pair<std::string, std::string> Socks5Bridge::ensureEndpointWithToken(const std::string& host, int port,
                                                                          const std::string& user,
                                                                          const std::string& password) {
    if (host.empty() || port <= 0 || port > 65535 || !ensureWinsock()) return {};

    UpstreamConfig desired{host, port, user, password, {}};
    BridgeState& s = bridgeState();
    std::lock_guard lifecycleLock(s.lifecycleMutex);
    {
        std::lock_guard lock(s.mutex);
        if (s.listener && s.listener->s != INVALID_SOCKET && s.localPort > 0 && s.config.matchesUpstream(desired)) {
            return {"127.0.0.1:" + std::to_string(s.localPort), s.config.localAuthToken};
        }
    }

    stopLocked(s);
    desired.localAuthToken = randomHexToken(24);
    if (desired.localAuthToken.empty()) return {};

    auto listener = std::make_shared<UniqueSocket>(
        ::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT));
    if (!*listener) return {};
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listener->s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) return {};
    if (::listen(listener->s, 32) == SOCKET_ERROR) return {};

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    if (::getsockname(listener->s, reinterpret_cast<sockaddr*>(&bound), &boundLen) == SOCKET_ERROR) return {};
    const int localPort = ::ntohs(bound.sin_port);
    if (localPort <= 0) return {};

    std::lock_guard lock(s.mutex);
    s.config = std::move(desired);
    s.listener = listener;
    s.localPort = localPort;
    auto stopFlag = std::make_shared<std::atomic<bool>>(false);
    auto activeClients = s.activeClients;
    s.stop = stopFlag;
    UpstreamConfig cfg = s.config;
    const std::string token = s.config.localAuthToken;
    s.acceptThread = std::thread([listener, cfg = std::move(cfg), stopFlag, activeClients] {
        const SOCKET ls = listener->s;
        while (!stopFlag->load(std::memory_order_acquire)) {
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(ls, &rd);
            timeval tv{0, 200'000};
            const int r = ::select(0, &rd, nullptr, nullptr, &tv);
            if (r <= 0) continue;
            SOCKET client = ::accept(ls, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                if (stopFlag->load(std::memory_order_acquire)) break;
                continue;
            }
            if (activeClients->load(std::memory_order_relaxed) >= kMaxConcurrentClients) {
                ::closesocket(client);
                continue;
            }
            activeClients->fetch_add(1, std::memory_order_relaxed);
            std::thread([client, cfg, stopFlag, activeClients] {
                handleClient(client, cfg, stopFlag, activeClients);
            }).detach();
        }
    });
    Log::info("Socks5Bridge", "listening on 127.0.0.1:" + std::to_string(localPort));
    return {"127.0.0.1:" + std::to_string(localPort), token};
}

void Socks5Bridge::stop() {
    BridgeState& s = bridgeState();
    std::lock_guard lifecycleLock(s.lifecycleMutex);
    stopLocked(s);
}

} // namespace ot::core
