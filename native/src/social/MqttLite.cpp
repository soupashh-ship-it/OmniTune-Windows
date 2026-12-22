#include <winsock2.h>
#include <ws2tcpip.h>

#include "social/MqttLite.h"
#include "core/Log.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace ot::social {

namespace {

SOCKET sockOf(std::uintptr_t v) { return static_cast<SOCKET>(v); }

void pushU16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void pushUtf8(std::vector<uint8_t>& out, std::string_view s) {
    const std::size_t n = (std::min<std::size_t>)(s.size(), 65535);
    pushU16(out, static_cast<uint16_t>(n));
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(s.data()),
               reinterpret_cast<const uint8_t*>(s.data()) + n);
}

bool recvExact(SOCKET s, uint8_t* dst, std::size_t len, const std::atomic<bool>& stopFlag) {
    std::size_t got = 0;
    while (got < len && !stopFlag.load(std::memory_order_relaxed)) {
        WSAPOLLFD pfd{s, POLLRDNORM, 0};
        const int ready = ::WSAPoll(&pfd, 1, 200);
        if (ready < 0) return false;
        if (ready == 0) continue;
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLRDNORM) == 0) return false;
        const int n = ::recv(s, reinterpret_cast<char*>(dst + got), static_cast<int>(len - got), 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return got == len;
}

void parseBrokerHostPort(std::string_view broker, std::string& host, std::string& port) {
    host = std::string(broker);
    port = "1883";
    if (const std::size_t c = broker.rfind(':'); c != std::string_view::npos && c > 0 && c + 1 < broker.size()) {
        const std::string_view p = broker.substr(c + 1);
        if (std::all_of(p.begin(), p.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
            host = std::string(broker.substr(0, c));
            port = std::string(p);
        }
    }
}

} // namespace

MqttClient::~MqttClient() { disconnect(); }

void MqttClient::setOnMessage(MessageHandler cb) {
    std::scoped_lock lock(_cbMu);
    _onMessage = std::move(cb);
}

std::vector<uint8_t> MqttClient::encodeRemainingLength(std::size_t len) {
    std::vector<uint8_t> out;
    do {
        uint8_t digit = static_cast<uint8_t>(len % 128);
        len /= 128;
        if (len > 0) digit |= 0x80U;
        out.push_back(digit);
    } while (len > 0);
    return out;
}

bool MqttClient::decodeRemainingLength(const uint8_t* data, std::size_t avail, std::size_t& valueOut,
                                       std::size_t& bytesUsed) {
    valueOut = 0;
    bytesUsed = 0;
    std::size_t mult = 1;
    for (std::size_t i = 0; i < 4; ++i) {
        if (i >= avail) return false;
        const uint8_t b = data[i];
        valueOut += static_cast<std::size_t>(b & 0x7FU) * mult;
        ++bytesUsed;
        if ((b & 0x80U) == 0) return true;
        mult *= 128;
    }
    return false;
}

bool MqttClient::sendPacket(const std::vector<uint8_t>& pkt) {
    std::scoped_lock lock(_sendMu);
    const SOCKET s = sockOf(_sock);
    if (s == INVALID_SOCKET) return false;
    std::size_t off = 0;
    while (off < pkt.size()) {
        const int n = ::send(s, reinterpret_cast<const char*>(pkt.data() + off),
                             static_cast<int>(pkt.size() - off), 0);
        if (n <= 0) return false;
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool MqttClient::connect(const ConnectOptions& opt, std::string* errorOut) {
    disconnect();

    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        if (errorOut) *errorOut = "WSAStartup failed";
        return false;
    }
    _wsa = true;

    std::string host, port;
    parseBrokerHostPort(opt.broker, host, port);

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        if (errorOut) *errorOut = "DNS resolution failed";
        disconnect();
        return false;
    }

    SOCKET s = INVALID_SOCKET;
    for (addrinfo* p = res; p; p = p->ai_next) {
        SOCKET cand = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (cand == INVALID_SOCKET) continue;
        u_long nb = 1;
        ::ioctlsocket(cand, FIONBIO, &nb);
        const int rc = ::connect(cand, p->ai_addr, static_cast<int>(p->ai_addrlen));
        if (rc == 0) {
            s = cand;
            break;
        }
        if (::WSAGetLastError() == WSAEWOULDBLOCK) {
            WSAPOLLFD pfd{cand, POLLWRNORM, 0};
            if (::WSAPoll(&pfd, 1, (std::max)(500, opt.timeoutMs)) > 0 &&
                (pfd.revents & POLLWRNORM) != 0 && (pfd.revents & POLLERR) == 0) {
                int soErr = 0;
                int soLen = sizeof(soErr);
                if (::getsockopt(cand, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &soLen) == 0 &&
                    soErr == 0) {
                    s = cand;
                    break;
                }
            }
        }
        ::closesocket(cand);
    }
    ::freeaddrinfo(res);

    if (s == INVALID_SOCKET) {
        if (errorOut) *errorOut = "TCP connect timed out";
        disconnect();
        return false;
    }

    u_long blocking = 0;
    ::ioctlsocket(s, FIONBIO, &blocking);
    DWORD tv = static_cast<DWORD>((std::max)(1000, opt.timeoutMs));
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

    _sock = static_cast<std::uintptr_t>(s);
    _stopping = false;

    // Build MQTT 3.1.1 CONNECT packet
    std::vector<uint8_t> vh;
    pushUtf8(vh, "MQTT");
    vh.push_back(4);   // protocol level 4 = 3.1.1
    uint8_t flags = 0x02;   // CleanSession
    if (!opt.willTopic.empty()) {
        flags |= 0x04;   // Will Flag
        if (opt.willRetain) flags |= 0x20;
    }
    vh.push_back(flags);
    pushU16(vh, static_cast<uint16_t>((std::clamp)(opt.keepAliveSec, 5, 3600)));

    std::vector<uint8_t> pl;
    pushUtf8(pl, opt.clientId);
    if (!opt.willTopic.empty()) {
        pushUtf8(pl, opt.willTopic);
        const std::size_t willLen = (std::min<std::size_t>)(opt.willPayload.size(), 65535);
        pushU16(pl, static_cast<uint16_t>(willLen));
        if (willLen > 0) {
            pl.insert(pl.end(), opt.willPayload.begin(), opt.willPayload.begin() + static_cast<std::ptrdiff_t>(willLen));
        }
    }

    const std::vector<uint8_t> rem = encodeRemainingLength(vh.size() + pl.size());
    std::vector<uint8_t> pkt;
    pkt.push_back(0x10);
    pkt.insert(pkt.end(), rem.begin(), rem.end());
    pkt.insert(pkt.end(), vh.begin(), vh.end());
    pkt.insert(pkt.end(), pl.begin(), pl.end());
    if (!sendPacket(pkt)) {
        if (errorOut) *errorOut = "CONNECT send failed";
        disconnect();
        return false;
    }

    // Read CONNACK (4 bytes: 0x20 0x02 flags returnCode)
    uint8_t connack[4]{};
    if (!recvExact(s, connack, 4, _stopping) || connack[0] != 0x20 || connack[1] != 2 || connack[3] != 0) {
        if (errorOut) *errorOut = "MQTT CONNACK rejected";
        disconnect();
        return false;
    }

    _connected = true;
    const std::uintptr_t readerSock = static_cast<std::uintptr_t>(s);
    _reader = std::thread([this, readerSock, ka = opt.keepAliveSec] { readerLoop(readerSock, ka); });
    return true;
}

bool MqttClient::subscribe(std::string_view topicFilter) {
    if (!_connected.load()) return false;
    std::vector<uint8_t> vh;
    pushU16(vh, _packetId.fetch_add(1));
    pushUtf8(vh, topicFilter);
    vh.push_back(0);   // QoS 0
    const std::vector<uint8_t> rem = encodeRemainingLength(vh.size());
    std::vector<uint8_t> pkt;
    pkt.push_back(0x82);
    pkt.insert(pkt.end(), rem.begin(), rem.end());
    pkt.insert(pkt.end(), vh.begin(), vh.end());
    return sendPacket(pkt);
}

bool MqttClient::publish(std::string_view topic, const uint8_t* payload, std::size_t size, bool retain) {
    if (!_connected.load()) return false;
    std::vector<uint8_t> vh;
    pushUtf8(vh, topic);
    const std::size_t total = vh.size() + size;
    const std::vector<uint8_t> rem = encodeRemainingLength(total);
    std::vector<uint8_t> pkt;
    pkt.reserve(1 + rem.size() + total);
    pkt.push_back(retain ? 0x31 : 0x30);
    pkt.insert(pkt.end(), rem.begin(), rem.end());
    pkt.insert(pkt.end(), vh.begin(), vh.end());
    if (payload && size > 0) pkt.insert(pkt.end(), payload, payload + size);
    return sendPacket(pkt);
}

void MqttClient::disconnect() {
    _stopping = true;
    if (_connected.exchange(false)) {
        const std::vector<uint8_t> disc = {0xE0, 0x00};
        (void)sendPacket(disc);
    }
    SOCKET toClose = INVALID_SOCKET;
    {
        std::scoped_lock lock(_sendMu);
        if (_sock != ~std::uintptr_t{0}) {
            toClose = sockOf(_sock);
            _sock = ~std::uintptr_t{0};
            ::shutdown(toClose, SD_BOTH);
        }
    }
    if (_reader.joinable()) _reader.join();
    if (toClose != INVALID_SOCKET) ::closesocket(toClose);
    if (_wsa) {
        ::WSACleanup();
        _wsa = false;
    }
}

void MqttClient::readerLoop(std::uintptr_t sock, int keepAliveSec) {
    const SOCKET s = sockOf(sock);
    auto lastPing = std::chrono::steady_clock::now();
    const auto pingEvery = std::chrono::milliseconds((std::max)(5, keepAliveSec / 2) * 1000);

    while (!_stopping.load(std::memory_order_relaxed)) {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastPing >= pingEvery) {
            const std::vector<uint8_t> ping = {0xC0, 0x00};
            if (!sendPacket(ping)) break;
            lastPing = now;
        }

        WSAPOLLFD pfd{s, POLLRDNORM, 0};
        const int ready = ::WSAPoll(&pfd, 1, 250);
        if (ready < 0) break;
        if (ready == 0) continue;
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLRDNORM) == 0) break;

        uint8_t fixedHdr = 0;
        if (!recvExact(s, &fixedHdr, 1, _stopping)) break;

        uint8_t rlBytes[4]{};
        std::size_t rlLen = 0;
        std::size_t remLen = 0;
        std::size_t mult = 1;
        bool rlOk = false;
        while (rlLen < 4) {
            if (!recvExact(s, &rlBytes[rlLen], 1, _stopping)) break;
            remLen += static_cast<std::size_t>(rlBytes[rlLen] & 0x7FU) * mult;
            const bool more = (rlBytes[rlLen] & 0x80U) != 0;
            ++rlLen;
            mult *= 128;
            if (!more) {
                rlOk = true;
                break;
            }
        }
        if (!rlOk || remLen > 2 * 1024 * 1024) break;

        std::vector<uint8_t> body(remLen);
        if (remLen > 0 && !recvExact(s, body.data(), remLen, _stopping)) break;

        const uint8_t pktType = static_cast<uint8_t>((fixedHdr >> 4) & 0x0F);
        if (pktType == 3 && remLen >= 2) {   // PUBLISH
            const uint16_t tLen = static_cast<uint16_t>((body[0] << 8) | body[1]);
            std::size_t pos = 2;
            if (pos + tLen <= remLen) {
                const std::string_view topic(reinterpret_cast<const char*>(body.data() + pos), tLen);
                pos += tLen;
                if ((fixedHdr & 0x06) != 0 && pos + 2 <= remLen) pos += 2;   // skip QoS > 0 packet id
                MessageHandler cb;
                {
                    std::scoped_lock lock(_cbMu);
                    cb = _onMessage;
                }
                if (cb) {
                    try { cb(topic, body.data() + pos, remLen - pos); }
                    catch (...) { try { ot::core::Log::warn("MQTT", "Invalid message discarded"); } catch (...) {} }
                }
            }
        }
    }
    _connected = false;
}

} // namespace ot::social
