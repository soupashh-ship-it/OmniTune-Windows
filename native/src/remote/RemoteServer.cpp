#include "remote/RemoteServer.h"

#include "core/Log.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <chrono>

namespace ot::remote {

namespace {

constexpr const char* kTag = "RemoteServer";
using SockLen = int;

int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t unixNow() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

SOCKET sock(std::uintptr_t s) { return static_cast<SOCKET>(s); }

bool setNonBlocking(SOCKET s) {
    u_long on = 1;
    return ::ioctlsocket(s, FIONBIO, &on) == 0;
}

} // namespace

struct Server::Shared {
    std::mutex mu;
    bool alive = true;
    SOCKET wake = INVALID_SOCKET;
    sockaddr_in wakeAddr{};
    std::vector<std::pair<uint64_t, Response>> replies;
    std::vector<std::pair<std::string, std::string>> events;
    std::vector<std::string> drops;
    std::vector<std::pair<std::string, std::string>> latest;
    std::vector<std::string> streamDevices;

    void poke() {
        std::scoped_lock lock(mu);
        if (!alive || wake == INVALID_SOCKET) return;
        const char b = 1;
        ::sendto(wake, &b, 1, 0, reinterpret_cast<const sockaddr*>(&wakeAddr), sizeof(wakeAddr));
    }
};

struct Server::Conn {
    SOCKET s = INVALID_SOCKET;
    uint64_t id = 0;
    std::string peer;
    std::string in;
    std::string out;
    std::size_t outPos = 0;
    int64_t lastActivity = 0;
    int64_t requestStart = 0;
    bool awaiting = false;
    int64_t awaitSince = 0;
    bool awaitHead = false;
    bool awaitKeepAlive = false;
    bool stream = false;
    std::string deviceId;
    int64_t lastSend = 0;
    bool closeAfterWrite = false;
    bool dead = false;
    std::size_t pending() const { return out.size() - outPos; }
};

Server::Server(Router& router) : _router(router) {}

Server::~Server() { stop(); }

bool Server::start(const Options& options, std::string* error, bool* inUse) {
    stop();
    _opt = options;
    if (inUse) *inUse = false;

    auto failWith = [&](std::string why) {
        if (error) *error = why;
        ot::core::Log::warn(kTag, why);
        if (_listen != ~std::uintptr_t{0}) ::closesocket(sock(_listen));
        if (_wake != ~std::uintptr_t{0}) ::closesocket(sock(_wake));
        _listen = _wake = ~std::uintptr_t{0};
        if (_wsa) ::WSACleanup();
        _wsa = false;
        return false;
    };

    WSADATA wsa{};
    if (const int rc = ::WSAStartup(MAKEWORD(2, 2), &wsa); rc != 0)
        return failWith("WSAStartup failed: " + std::to_string(rc));
    _wsa = true;

    in_addr bindAddr{};
    if (::inet_pton(AF_INET, _opt.bindAddress.c_str(), &bindAddr) != 1)
        return failWith("Invalid bind address: " + _opt.bindAddress);

    SOCKET ls = INVALID_SOCKET;
    int lastErr = 0;
    uint16_t bound = 0;
    for (int i = 0; i < (std::max)(1, _opt.portAttempts) && ls == INVALID_SOCKET; ++i) {
        const int port = static_cast<int>(_opt.port) + i;
        if (port > 65535) break;
        SOCKET s = ::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0,
                                WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
        if (s == INVALID_SOCKET)
            return failWith("WSASocketW failed: " + std::to_string(::WSAGetLastError()));
        BOOL exclusive = TRUE;
        ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr = bindAddr;
        addr.sin_port = ::htons(static_cast<uint16_t>(port));
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 && ::listen(s, SOMAXCONN) == 0 &&
            setNonBlocking(s)) {
            ls = s;
            bound = static_cast<uint16_t>(port);
        } else {
            lastErr = ::WSAGetLastError();
            ::closesocket(s);
            if (lastErr != WSAEADDRINUSE && lastErr != WSAEACCES) break;
        }
    }
    if (ls == INVALID_SOCKET) {
        const bool taken = lastErr == WSAEADDRINUSE || lastErr == WSAEACCES;
        if (inUse) *inUse = taken;
        return failWith(taken ? "Remote ports " + std::to_string(_opt.port) + ".." +
                                    std::to_string(_opt.port + (std::max)(1, _opt.portAttempts) - 1) + " are in use"
                              : "Remote bind failed: " + std::to_string(lastErr));
    }
    _listen = static_cast<std::uintptr_t>(ls);

    SOCKET ws = ::WSASocketW(AF_INET, SOCK_DGRAM, IPPROTO_UDP, nullptr, 0,
                             WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (ws == INVALID_SOCKET) return failWith("Wake socket failed: " + std::to_string(::WSAGetLastError()));
    _wake = static_cast<std::uintptr_t>(ws);
    sockaddr_in wa{};
    wa.sin_family = AF_INET;
    wa.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
    SockLen waLen = sizeof(wa);
    if (::bind(ws, reinterpret_cast<const sockaddr*>(&wa), sizeof(wa)) != 0 ||
        ::getsockname(ws, reinterpret_cast<sockaddr*>(&wa), &waLen) != 0 || !setNonBlocking(ws)) {
        return failWith("Wake socket bind failed: " + std::to_string(::WSAGetLastError()));
    }

    auto nextShared = std::make_shared<Shared>();
    nextShared->wake = ws;
    nextShared->wakeAddr = wa;
    {
        std::scoped_lock lock(_sharedMu);
        _shared = std::move(nextShared);
    }
    _port = bound;
    _running = true;
    _thread = std::thread([this] { run(); });
    ot::core::Log::info(kTag, "Listening on " + _opt.bindAddress + ":" + std::to_string(bound));
    return true;
}

void Server::stop() {
    if (!_thread.joinable()) return;
    _running = false;
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (s) s->poke();
    _thread.join();
    if (s) {
        std::scoped_lock lock(s->mu);
        s->alive = false;
        s->replies.clear();
        s->events.clear();
        s->streamDevices.clear();
        s->wake = INVALID_SOCKET;
    }
    {
        std::scoped_lock lock(_sharedMu);
        _shared.reset();
    }
    for (auto& c : _conns) {
        if (c->s != INVALID_SOCKET) ::closesocket(c->s);
    }
    _conns.clear();
    if (_listen != ~std::uintptr_t{0}) ::closesocket(sock(_listen));
    if (_wake != ~std::uintptr_t{0}) ::closesocket(sock(_wake));
    _listen = _wake = ~std::uintptr_t{0};
    _port = 0;
    _streams = 0;
    if (_wsa) ::WSACleanup();
    _wsa = false;
    ot::core::Log::info(kTag, "Stopped");
}

void Server::broadcast(const std::string& event, std::string data) {
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (!s) return;
    {
        std::scoped_lock lock(s->mu);
        if (!s->alive) return;
        if (event != "pos") {
            auto it = std::find_if(s->latest.begin(), s->latest.end(),
                                   [&](const auto& e) { return e.first == event; });
            if (it == s->latest.end()) s->latest.emplace_back(event, data);
            else it->second = data;
        }
        auto it = std::find_if(s->events.begin(), s->events.end(),
                               [&](const auto& e) { return e.first == event; });
        if (it == s->events.end()) s->events.emplace_back(event, std::move(data));
        else it->second = std::move(data);
    }
    s->poke();
}

std::string Server::latest(const std::string& event) const {
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (!s) return {};
    std::scoped_lock lock(s->mu);
    for (const auto& [name, data] : s->latest) {
        if (name == event) return data;
    }
    return {};
}

void Server::dropDevice(const std::string& deviceId) {
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (!s) return;
    {
        std::scoped_lock lock(s->mu);
        if (!s->alive) return;
        s->drops.push_back(deviceId);
    }
    s->poke();
}

std::vector<std::string> Server::streamDevices() const {
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (!s) return {};
    std::scoped_lock lock(s->mu);
    return s->streamDevices;
}

void Server::write(Conn& c, std::string data) {
    if (c.dead) return;
    if (c.outPos > 0 && c.outPos == c.out.size()) {
        c.out.clear();
        c.outPos = 0;
    }
    constexpr std::size_t kMaxHttpOutBufferBytes = 16 * 1024 * 1024;
    const std::size_t maxPending = c.stream ? _opt.maxStreamBacklog : kMaxHttpOutBufferBytes;
    const std::size_t pending = c.pending();
    if (data.size() > maxPending || pending > maxPending - data.size()) {
        ot::core::Log::info(kTag, c.stream ? "Disconnected slow SSE phone stream"
                                           : "Disconnected slow HTTP phone remote client");
        c.out.clear();
        c.outPos = 0;
        c.dead = true;
        return;
    }
    c.out += data;
    flush(c);
}

void Server::flush(Conn& c) {
    while (c.pending() > 0) {
        const int chunk = static_cast<int>((std::min<std::size_t>)(c.pending(), 256 * 1024));
        const int n = ::send(c.s, c.out.data() + c.outPos, chunk, 0);
        if (n > 0) {
            c.outPos += static_cast<std::size_t>(n);
            c.lastSend = steadyMs();
            continue;
        }
        if (n == SOCKET_ERROR && ::WSAGetLastError() == WSAEWOULDBLOCK) break;
        c.dead = true;
        return;
    }
    if (c.pending() == 0) {
        c.out.clear();
        c.outPos = 0;
        if (c.closeAfterWrite) {
            ::shutdown(c.s, SD_SEND);
            c.dead = true;
        }
    } else if (c.stream && c.pending() > _opt.maxStreamBacklog) {
        ot::core::Log::info(kTag, "Disconnected slow SSE phone stream");
        c.out.clear();
        c.outPos = 0;
        c.dead = true;
    }
}

void Server::closeConn(Conn& c) {
    if (c.s != INVALID_SOCKET) ::closesocket(c.s);
    c.s = INVALID_SOCKET;
}

void Server::streamsChanged() {
    std::size_t n = 0;
    std::vector<std::string> devices;
    for (const auto& c : _conns) {
        if (c->stream && !c->dead) {
            ++n;
            devices.push_back(c->deviceId);
        }
    }
    const bool changed = n != _streams.load();
    _streams = n;
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    if (s) {
        std::scoped_lock lock(s->mu);
        s->streamDevices = std::move(devices);
    }
    if (changed && onStreamsChanged) onStreamsChanged();
}

void Server::dispatch(Conn& c, Request req, int64_t now) {
    const bool head = req.method == "HEAD";
    const bool keep = req.keepAlive();
    std::shared_ptr<Shared> s;
    {
        std::scoped_lock lock(_sharedMu);
        s = _shared;
    }
    std::weak_ptr<Shared> weak = s;
    const uint64_t id = c.id;
    Reply reply = [weak, id](Response r) {
        auto s = weak.lock();
        if (!s) return;
        {
            std::scoped_lock lock(s->mu);
            if (!s->alive) return;
            s->replies.emplace_back(id, std::move(r));
        }
        s->poke();
    };
    Outcome o = _router.handle(req, c.peer, now, unixNow(), std::move(reply));
    switch (o.kind) {
        case Outcome::Kind::Respond:
            if (!keep) c.closeAfterWrite = true;
            write(c, serialize(o.response, keep, head));
            break;
        case Outcome::Kind::Async:
            c.awaiting = true;
            c.awaitSince = now;
            c.awaitHead = head;
            c.awaitKeepAlive = keep;
            break;
        case Outcome::Kind::Stream: {
            std::size_t open = 0;
            for (const auto& other : _conns) {
                if (other->stream && !other->dead) ++open;
            }
            if (open >= _opt.maxStreams) {
                c.closeAfterWrite = true;
                write(c, serialize(Response::error(503), false));
                break;
            }
            c.stream = true;
            c.deviceId = o.device.id;
            c.in.clear();
            std::string first = sseHead();
            if (s) {
                std::scoped_lock lock(s->mu);
                for (const auto& [name, data] : s->latest) first += sseEvent(name, data);
            }
            write(c, std::move(first));
            streamsChanged();
            break;
        }
    }
}

void Server::processInput(Conn& c, int64_t now) {
    while (!c.dead && !c.awaiting && !c.stream && !c.closeAfterWrite && !c.in.empty()) {
        Request req;
        const ParseResult pr = parseRequest(c.in, req, _opt.limits);
        if (pr.status == ParseStatus::Incomplete) {
            if (c.requestStart == 0) c.requestStart = now;
            return;
        }
        if (pr.status == ParseStatus::Error) {
            c.closeAfterWrite = true;
            c.in.clear();
            write(c, serialize(Response::error(pr.error), false));
            return;
        }
        c.in.erase(0, pr.consumed);
        c.requestStart = c.in.empty() ? 0 : now;
        dispatch(c, std::move(req), now);
    }
}

void Server::processOutbox(int64_t now) {
    std::vector<std::pair<uint64_t, Response>> replies;
    std::vector<std::pair<std::string, std::string>> events;
    std::vector<std::string> drops;
    {
        std::scoped_lock lock(_shared->mu);
        replies.swap(_shared->replies);
        events.swap(_shared->events);
        drops.swap(_shared->drops);
    }
    for (auto& [id, response] : replies) {
        auto it = std::find_if(_conns.begin(), _conns.end(), [id = id](const auto& c) { return c->id == id; });
        if (it == _conns.end()) continue;
        Conn& c = **it;
        if (!c.awaiting || c.dead) continue;
        c.awaiting = false;
        c.lastActivity = now;
        if (!c.awaitKeepAlive) c.closeAfterWrite = true;
        write(c, serialize(response, c.awaitKeepAlive, c.awaitHead));
        processInput(c, now);
    }
    if (!events.empty()) {
        std::string frames;
        for (const auto& [name, data] : events) frames += sseEvent(name, data);
        for (auto& c : _conns) {
            if (c->stream && !c->dead) write(*c, frames);
        }
    }
    bool dropped = false;
    for (const auto& device : drops) {
        for (auto& c : _conns) {
            if (c->deviceId == device && !c->dead) {
                c->dead = true;
                dropped = dropped || c->stream;
            }
        }
    }
    if (dropped) streamsChanged();
}

void Server::run() {
    ::SetThreadDescription(::GetCurrentThread(), L"ot-remote");
    int64_t nextTick = 0;
    std::vector<WSAPOLLFD> fds;
    while (_running) {
        int64_t now = steadyMs();
        fds.clear();
        fds.push_back({sock(_wake), POLLRDNORM, 0});
        const bool accepting = _conns.size() < _opt.maxConnections;
        if (accepting) fds.push_back({sock(_listen), POLLRDNORM, 0});
        const std::size_t base = fds.size();
        int64_t deadline = INT64_MAX;
        if (_streams.load() > 0) {
            if (nextTick == 0) nextTick = now + _opt.tickMs;
            deadline = (std::min)(deadline, nextTick);
        } else {
            nextTick = 0;
        }
        for (const auto& c : _conns) {
            SHORT ev = 0;
            if (!c->closeAfterWrite && (c->stream || c->in.size() < _opt.limits.maxHeaderBytes + _opt.limits.maxBodyBytes + 4))
                ev |= POLLRDNORM;
            if (c->pending() > 0) ev |= POLLWRNORM;
            fds.push_back({c->s, ev, 0});
            if (c->stream) deadline = (std::min)(deadline, c->lastSend + _opt.heartbeatMs);
            else if (c->awaiting) deadline = (std::min)(deadline, c->awaitSince + _opt.replyTimeoutMs);
            else if (c->requestStart) deadline = (std::min)(deadline, c->requestStart + _opt.requestTimeoutMs);
            else deadline = (std::min)(deadline, c->lastActivity + _opt.idleTimeoutMs);
        }
        const INT timeout =
            deadline == INT64_MAX ? -1 : static_cast<INT>(std::clamp<int64_t>(deadline - now, 0, 60'000));
        const int n = ::WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeout);
        if (!_running) break;
        if (n == SOCKET_ERROR) {
            ot::core::Log::warn(kTag, "WSAPoll failed: " + std::to_string(::WSAGetLastError()));
            ::Sleep(50);
            continue;
        }
        now = steadyMs();

        if (fds[0].revents & POLLRDNORM) {
            char buf[64];
            while (::recv(sock(_wake), buf, sizeof(buf), 0) > 0) {
            }
        }
        processOutbox(now);

        if (accepting && (fds[1].revents & (POLLRDNORM | POLLERR))) {
            for (;;) {
                sockaddr_in from{};
                SockLen fromLen = sizeof(from);
                SOCKET s = ::accept(sock(_listen), reinterpret_cast<sockaddr*>(&from), &fromLen);
                if (s == INVALID_SOCKET) break;
                if (_conns.size() >= _opt.maxConnections || !setNonBlocking(s)) {
                    ::closesocket(s);
                    break;
                }
                BOOL noDelay = TRUE;
                ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
                auto c = std::make_unique<Conn>();
                c->s = s;
                c->id = _nextId++;
                char ip[INET_ADDRSTRLEN]{};
                ::inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
                c->peer = ip;
                c->lastActivity = c->lastSend = now;
                _conns.push_back(std::move(c));
            }
        }

        const std::size_t polled = fds.size() - base;
        for (std::size_t i = 0; i < polled && i < _conns.size(); ++i) {
            Conn& c = *_conns[i];
            const SHORT re = fds[base + i].revents;
            if (c.dead || re == 0) continue;
            if (re & POLLNVAL) {
                c.dead = true;
                continue;
            }
            if (re & (POLLRDNORM | POLLHUP | POLLERR)) {
                char buf[8192];
                int discarded = 0;
                constexpr int kMaxSseDiscardPerTick = 64 * 1024;
                for (;;) {
                    const int got = ::recv(c.s, buf, sizeof(buf), 0);
                    if (got > 0) {
                        c.lastActivity = now;
                        if (c.stream) {
                            discarded += got;
                            if (discarded >= kMaxSseDiscardPerTick) break;
                            continue;
                        }
                        c.in.append(buf, static_cast<std::size_t>(got));
                        if (c.in.size() > _opt.limits.maxHeaderBytes + _opt.limits.maxBodyBytes + 4) break;
                        continue;
                    }
                    if (got == 0 || ::WSAGetLastError() != WSAEWOULDBLOCK) {
                        c.dead = true;
                        c.in.clear();
                    }
                    break;
                }
                processInput(c, now);
            }
            if (!c.dead && (re & POLLWRNORM)) flush(c);
        }

        for (auto& cp : _conns) {
            Conn& c = *cp;
            if (c.dead) continue;
            if (c.stream) {
                if (now - c.lastSend >= _opt.heartbeatMs) write(c, sseComment("ping"));
            } else if (c.awaiting) {
                if (now - c.awaitSince >= _opt.replyTimeoutMs) {
                    c.awaiting = false;
                    c.closeAfterWrite = true;
                    write(c, serialize(Response::error(504), false));
                }
            } else if (c.requestStart) {
                if (now - c.requestStart >= _opt.requestTimeoutMs) {
                    c.closeAfterWrite = true;
                    c.in.clear();
                    write(c, serialize(Response::error(408), false));
                }
            } else if (c.pending() == 0 && now - c.lastActivity >= _opt.idleTimeoutMs) {
                c.dead = true;
            }
        }

        if (_streams.load() > 0 && nextTick && now >= nextTick) {
            nextTick = now + _opt.tickMs;
            if (onTick) onTick();
        }

        bool streamGone = false;
        for (auto& c : _conns) {
            if (c->dead) {
                streamGone = streamGone || c->stream;
                closeConn(*c);
            }
        }
        std::erase_if(_conns, [](const auto& c) { return c->dead; });
        if (streamGone) streamsChanged();
    }
}

} // namespace ot::remote
