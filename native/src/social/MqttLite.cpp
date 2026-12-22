#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <schannel.h>
#include <security.h>
#include <wincrypt.h>

#include "social/MqttLite.h"
#include "core/Log.h"
#include "core/Util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <vector>

#ifndef SP_PROT_TLS1_2_CLIENT
#define SP_PROT_TLS1_2_CLIENT 0x00000800
#endif
#ifndef SP_PROT_TLS1_3_CLIENT
#define SP_PROT_TLS1_3_CLIENT 0x00002000
#endif
#ifndef SCH_CRED_MANUAL_CRED_VALIDATION
#define SCH_CRED_MANUAL_CRED_VALIDATION 0x00000008
#endif
#ifndef SCH_CRED_NO_DEFAULT_CREDS
#define SCH_CRED_NO_DEFAULT_CREDS 0x00000010
#endif
#ifndef SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT
#define SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT 0x00000400
#endif

namespace ot::social {

namespace {

constexpr std::size_t kMaxTlsHandshakeBytes = 64 * 1024;
constexpr std::size_t kMaxTlsEncBufBytes = 2 * 1024 * 1024;
constexpr std::size_t kMaxMqttPacketBytes = 2 * 1024 * 1024;

SOCKET sockOf(std::uintptr_t v) { return static_cast<SOCKET>(v); }

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool rawSendAll(SOCKET s, const uint8_t* data, std::size_t len) {
    std::size_t off = 0;
    while (off < len) {
        const int n = ::send(s, reinterpret_cast<const char*>(data + off),
                             static_cast<int>((std::min<std::size_t>)(len - off, 65536)), 0);
        if (n <= 0) return false;
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool rawRecvChunk(SOCKET s, uint8_t* dst, std::size_t cap, int timeoutMs,
                  const std::atomic<bool>& stopFlag, int& outRead) {
    outRead = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!stopFlag.load(std::memory_order_relaxed)) {
        int waitMs = 200;
        if (timeoutMs > 0) {
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 deadline - std::chrono::steady_clock::now())
                                 .count();
            if (rem <= 0) return false;
            waitMs = static_cast<int>((std::min<int64_t>)(rem, 200));
        }
        WSAPOLLFD pfd{s, POLLRDNORM, 0};
        const int ready = ::WSAPoll(&pfd, 1, waitMs);
        if (ready < 0) return false;
        if (ready == 0) continue;
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLRDNORM) == 0) return false;
        const int n = ::recv(s, reinterpret_cast<char*>(dst), static_cast<int>(cap), 0);
        if (n <= 0) return false;
        outRead = n;
        return true;
    }
    return false;
}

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

bool verifySslPeerCertificate(CtxtHandle* ctx, const std::wstring& host, std::string* errorOut) {
    PCCERT_CONTEXT cert = nullptr;
    if (::QueryContextAttributesW(ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert) != SEC_E_OK || !cert) {
        if (errorOut) *errorOut = "TLS server certificate missing";
        return false;
    }

    CERT_CHAIN_PARA chainPara{};
    chainPara.cbSize = sizeof(chainPara);
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    const BOOL chainOk = ::CertGetCertificateChain(
        nullptr, cert, nullptr, cert->hCertStore, &chainPara,
        CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT, nullptr, &chain);
    if (!chainOk || !chain) {
        ::CertFreeCertificateContext(cert);
        if (errorOut) *errorOut = "TLS certificate chain build failed";
        return false;
    }

    SSL_EXTRA_CERT_CHAIN_POLICY_PARA sslPara{};
    sslPara.cbSize = sizeof(sslPara);
    sslPara.dwAuthType = AUTHTYPE_SERVER;
    sslPara.fdwChecks = 0;
    sslPara.pwszServerName = host.empty() ? nullptr : const_cast<LPWSTR>(host.c_str());

    CERT_CHAIN_POLICY_PARA policyPara{};
    policyPara.cbSize = sizeof(policyPara);
    policyPara.pvExtraPolicyPara = &sslPara;

    CERT_CHAIN_POLICY_STATUS policyStatus{};
    policyStatus.cbSize = sizeof(policyStatus);

    const BOOL policyOk = ::CertVerifyCertificateChainPolicy(
        CERT_CHAIN_POLICY_SSL, chain, &policyPara, &policyStatus);
    const DWORD policyErr = policyStatus.dwError;

    ::CertFreeCertificateChain(chain);
    ::CertFreeCertificateContext(cert);

    if (!policyOk || policyErr != ERROR_SUCCESS) {
        if (errorOut) *errorOut = "TLS certificate verification failed (code " + std::to_string(policyErr) + ")";
        return false;
    }
    return true;
}

bool recvExactPlain(SOCKET s, uint8_t* dst, std::size_t len, const std::atomic<bool>& stopFlag) {
    std::size_t got = 0;
    while (got < len && !stopFlag.load(std::memory_order_relaxed)) {
        int n = 0;
        if (!rawRecvChunk(s, dst + got, len - got, 0, stopFlag, n)) return false;
        got += static_cast<std::size_t>(n);
    }
    return got == len;
}

} // namespace

struct MqttClient::TlsState {
    CredHandle cred{};
    CtxtHandle ctx{};
    bool hasCred = false;
    bool hasCtx = false;
    SecPkgContext_StreamSizes sizes{};
    std::vector<uint8_t> encBuf;
    std::vector<uint8_t> plainBuf;

    ~TlsState() { cleanup(); }

    void cleanup() {
        if (hasCtx) {
            ::DeleteSecurityContext(&ctx);
            SecInvalidateHandle(&ctx);
            hasCtx = false;
        }
        if (hasCred) {
            ::FreeCredentialsHandle(&cred);
            SecInvalidateHandle(&cred);
            hasCred = false;
        }
        encBuf.clear();
        plainBuf.clear();
    }

    bool handshake(SOCKET s, const std::string& host, int timeoutMs,
                   const std::atomic<bool>& stopFlag, std::string* errorOut) {
        SCHANNEL_CRED credData{};
        credData.dwVersion = SCHANNEL_CRED_VERSION;
        credData.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_3_CLIENT;
        credData.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS |
                           SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;

        TimeStamp expiry{};
        SECURITY_STATUS st = ::AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND, nullptr, &credData,
            nullptr, nullptr, &cred, &expiry);
        if (st != SEC_E_OK) {
            // Fallback when OS build rejects explicit TLS 1.3 bit in SCHANNEL_CRED.
            credData.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
            st = ::AcquireCredentialsHandleW(
                nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND, nullptr, &credData,
                nullptr, nullptr, &cred, &expiry);
        }
        if (st != SEC_E_OK) {
            if (errorOut) *errorOut = "TLS AcquireCredentialsHandle failed";
            return false;
        }
        hasCred = true;

        const std::wstring hostW = ot::core::toWide(host);
        constexpr DWORD kReqFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                    ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                                    ISC_REQ_MANUAL_CRED_VALIDATION;
        DWORD outFlags = 0;

        SecBuffer initOut{0, SECBUFFER_TOKEN, nullptr};
        SecBufferDesc initDesc{SECBUFFER_VERSION, 1, &initOut};
        st = ::InitializeSecurityContextW(
            &cred, nullptr, const_cast<LPWSTR>(hostW.c_str()), kReqFlags, 0, SECURITY_NATIVE_DREP,
            nullptr, 0, &ctx, &initDesc, &outFlags, &expiry);
        if (st != SEC_I_CONTINUE_NEEDED && st != SEC_E_OK) {
            if (errorOut) *errorOut = "TLS ClientHello initialization failed";
            return false;
        }
        hasCtx = true;

        if (initOut.pvBuffer && initOut.cbBuffer > 0) {
            const bool sent = rawSendAll(s, static_cast<const uint8_t*>(initOut.pvBuffer), initOut.cbBuffer);
            ::FreeContextBuffer(initOut.pvBuffer);
            if (!sent) {
                if (errorOut) *errorOut = "TLS ClientHello send failed";
                return false;
            }
        }

        const int hsTimeout = (std::max)(1000, timeoutMs);
        std::vector<uint8_t> inRaw;
        while (st == SEC_I_CONTINUE_NEEDED || st == SEC_E_INCOMPLETE_MESSAGE) {
            uint8_t chunk[8192];
            int n = 0;
            if (!rawRecvChunk(s, chunk, sizeof(chunk), hsTimeout, stopFlag, n)) {
                if (errorOut) *errorOut = "TLS handshake read failed or timed out";
                return false;
            }
            if (inRaw.size() + static_cast<std::size_t>(n) > kMaxTlsHandshakeBytes) {
                if (errorOut) *errorOut = "TLS handshake exceeded size cap";
                return false;
            }
            inRaw.insert(inRaw.end(), chunk, chunk + n);

            while (!inRaw.empty()) {
                SecBuffer inBufs[2]{};
                inBufs[0] = {static_cast<unsigned long>(inRaw.size()), SECBUFFER_TOKEN, inRaw.data()};
                inBufs[1] = {0, SECBUFFER_EMPTY, nullptr};
                SecBufferDesc inDesc{SECBUFFER_VERSION, 2, inBufs};

                SecBuffer outBuf{0, SECBUFFER_TOKEN, nullptr};
                SecBufferDesc outDesc{SECBUFFER_VERSION, 1, &outBuf};
                st = ::InitializeSecurityContextW(
                    &cred, &ctx, const_cast<LPWSTR>(hostW.c_str()), kReqFlags, 0, SECURITY_NATIVE_DREP,
                    &inDesc, 0, nullptr, &outDesc, &outFlags, &expiry);

                if (outBuf.pvBuffer && outBuf.cbBuffer > 0) {
                    const bool ok = rawSendAll(s, static_cast<const uint8_t*>(outBuf.pvBuffer), outBuf.cbBuffer);
                    ::FreeContextBuffer(outBuf.pvBuffer);
                    if (!ok) {
                        if (errorOut) *errorOut = "TLS handshake send failed";
                        return false;
                    }
                }

                if (st == SEC_E_INCOMPLETE_MESSAGE) break;
                if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer > 0) {
                    const std::size_t rem = inBufs[1].cbBuffer;
                    if (rem <= inRaw.size())
                        inRaw.erase(inRaw.begin(), inRaw.end() - static_cast<std::ptrdiff_t>(rem));
                    else
                        inRaw.clear();
                } else {
                    inRaw.clear();
                }

                if (st == SEC_E_OK) {
                    if (!inRaw.empty()) {
                        encBuf.insert(encBuf.end(), inRaw.begin(), inRaw.end());
                    }
                    break;
                }
                if (st != SEC_I_CONTINUE_NEEDED) {
                    if (errorOut) *errorOut = "TLS handshake rejected";
                    return false;
                }
            }
        }
        if (st != SEC_E_OK) {
            if (errorOut) *errorOut = "TLS handshake did not complete";
            return false;
        }
        if (!verifySslPeerCertificate(&ctx, hostW, errorOut)) {
            return false;
        }
        if (::QueryContextAttributesW(&ctx, SECPKG_ATTR_STREAM_SIZES, &sizes) != SEC_E_OK ||
            sizes.cbMaximumMessage == 0) {
            if (errorOut) *errorOut = "TLS stream sizes query failed";
            return false;
        }
        return true;
    }

    bool sendAll(SOCKET s, const uint8_t* data, std::size_t len) {
        std::size_t off = 0;
        while (off < len) {
            const std::size_t chunk = (std::min<std::size_t>)(len - off, sizes.cbMaximumMessage);
            std::vector<uint8_t> frame(sizes.cbHeader + chunk + sizes.cbTrailer);
            std::memcpy(frame.data() + sizes.cbHeader, data + off, chunk);

            SecBuffer bufs[4]{};
            bufs[0] = {sizes.cbHeader, SECBUFFER_STREAM_HEADER, frame.data()};
            bufs[1] = {static_cast<unsigned long>(chunk), SECBUFFER_DATA, frame.data() + sizes.cbHeader};
            bufs[2] = {sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, frame.data() + sizes.cbHeader + chunk};
            bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

            if (::EncryptMessage(&ctx, 0, &desc, 0) != SEC_E_OK) return false;
            const std::size_t total = static_cast<std::size_t>(bufs[0].cbBuffer) + bufs[1].cbBuffer + bufs[2].cbBuffer;
            if (!rawSendAll(s, frame.data(), total)) return false;
            off += chunk;
        }
        return true;
    }

    bool recvExact(SOCKET s, uint8_t* dst, std::size_t len, int timeoutMs, const std::atomic<bool>& stopFlag) {
        while (plainBuf.size() < len && !stopFlag.load(std::memory_order_relaxed)) {
            if (!encBuf.empty()) {
                SecBuffer bufs[4]{};
                bufs[0] = {static_cast<unsigned long>(encBuf.size()), SECBUFFER_DATA, encBuf.data()};
                bufs[1] = {0, SECBUFFER_EMPTY, nullptr};
                bufs[2] = {0, SECBUFFER_EMPTY, nullptr};
                bufs[3] = {0, SECBUFFER_EMPTY, nullptr};
                SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};
                const SECURITY_STATUS st = ::DecryptMessage(&ctx, &desc, 0, nullptr);
                if (st == SEC_E_OK) {
                    std::vector<uint8_t> extra;
                    for (const auto& b : bufs) {
                        if (b.BufferType == SECBUFFER_DATA && b.pvBuffer && b.cbBuffer > 0) {
                            const auto* p = static_cast<const uint8_t*>(b.pvBuffer);
                            plainBuf.insert(plainBuf.end(), p, p + b.cbBuffer);
                        } else if (b.BufferType == SECBUFFER_EXTRA && b.pvBuffer && b.cbBuffer > 0) {
                            const auto* p = static_cast<const uint8_t*>(b.pvBuffer);
                            extra.assign(p, p + b.cbBuffer);
                        }
                    }
                    encBuf = std::move(extra);
                    continue;
                }
                if (st == SEC_I_CONTEXT_EXPIRED) return false;
                if (st != SEC_E_INCOMPLETE_MESSAGE) return false;
            }
            if (plainBuf.size() >= len) break;
            uint8_t chunk[8192];
            int n = 0;
            if (!rawRecvChunk(s, chunk, sizeof(chunk), timeoutMs, stopFlag, n)) return false;
            if (encBuf.size() + static_cast<std::size_t>(n) > kMaxTlsEncBufBytes) return false;
            encBuf.insert(encBuf.end(), chunk, chunk + n);
        }
        if (plainBuf.size() < len) return false;
        std::memcpy(dst, plainBuf.data(), len);
        plainBuf.erase(plainBuf.begin(), plainBuf.begin() + static_cast<std::ptrdiff_t>(len));
        return true;
    }
};

MqttClient::MqttClient() = default;
MqttClient::~MqttClient() { disconnect(); }

void MqttClient::setOnMessage(MessageHandler cb) {
    std::scoped_lock lock(_cbMu);
    _onMessage = std::move(cb);
}

bool MqttClient::isLoopbackHost(std::string_view host) {
    std::string h = lowerAscii(host);
    while (!h.empty() && h.back() == '.') h.pop_back();
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') {
        h = h.substr(1, h.size() - 2);
    }
    if (h.empty()) return false;
    if (h == "localhost") return true;
    in_addr v4{};
    if (::inet_pton(AF_INET, h.c_str(), &v4) == 1) {
        return (ntohl(v4.S_un.S_addr) & 0xFF000000u) == 0x7F000000u;
    }
    in6_addr v6{};
    if (::inet_pton(AF_INET6, h.c_str(), &v6) == 1) {
        if (IN6_IS_ADDR_LOOPBACK(&v6)) return true;
        if (IN6_IS_ADDR_V4MAPPED(&v6)) {
            uint32_t mapped = 0;
            std::memcpy(&mapped, &v6.u.Byte[12], 4);
            return (ntohl(mapped) & 0xFF000000u) == 0x7F000000u;
        }
    }
    return false;
}

MqttClient::BrokerSpec MqttClient::parseBrokerSpec(std::string_view broker,
                                                   std::optional<bool> explicitTls,
                                                   bool allowInsecurePlaintext) {
    BrokerSpec spec;
    std::string_view s = broker;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);

    std::optional<bool> schemeTls;
    const std::string low = lowerAscii(s);
    if (low.starts_with("mqtts://")) { schemeTls = true; s.remove_prefix(8); }
    else if (low.starts_with("ssl://")) { schemeTls = true; s.remove_prefix(6); }
    else if (low.starts_with("tls://")) { schemeTls = true; s.remove_prefix(6); }
    else if (low.starts_with("mqtt://")) { schemeTls = false; s.remove_prefix(7); }
    else if (low.starts_with("tcp://")) { schemeTls = false; s.remove_prefix(6); }

    bool portExplicit = false;
    if (!s.empty() && s.front() == '[') {
        const auto close = s.find(']');
        if (close != std::string_view::npos) {
            spec.host = std::string(s.substr(1, close - 1));
            if (close + 1 < s.size() && s[close + 1] == ':') {
                const auto p = s.substr(close + 2);
                if (!p.empty() && std::all_of(p.begin(), p.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
                    spec.port = std::string(p);
                    portExplicit = true;
                }
            }
        }
    } else {
        spec.host = std::string(s);
        if (const std::size_t c = s.rfind(':'); c != std::string_view::npos && c > 0 && c + 1 < s.size() &&
            s.find(':') == c) {
            const std::string_view p = s.substr(c + 1);
            if (std::all_of(p.begin(), p.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
                spec.host = std::string(s.substr(0, c));
                spec.port = std::string(p);
                portExplicit = true;
            }
        }
    }

    spec.loopback = isLoopbackHost(spec.host);
    if (!portExplicit) {
        const bool defaultPlain = (explicitTls.has_value() && !*explicitTls) ||
                                  (!explicitTls.has_value() && schemeTls.has_value() && !*schemeTls);
        spec.port = defaultPlain ? "1883" : "8883";
    }

    if (explicitTls.has_value()) {
        spec.tls = *explicitTls;
    } else if (schemeTls.has_value()) {
        spec.tls = *schemeTls;
    } else if (spec.port == "8883") {
        spec.tls = true;
    } else if (spec.port == "1883") {
        spec.tls = false;
    } else {
        // Non-8883 explicit ports default to TLS for remote brokers, plaintext for loopback unit tests.
        spec.tls = !spec.loopback;
    }

    if (spec.host.empty()) {
        spec.rejected = true;
        spec.error = "Empty MQTT broker host";
    } else if (!spec.tls && !spec.loopback && !allowInsecurePlaintext) {
        spec.rejected = true;
        spec.error = "Refusing plaintext MQTT for non-loopback host; use TLS port 8883";
    }
    return spec;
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
    if (_tls) return _tls->sendAll(s, pkt.data(), pkt.size());
    return rawSendAll(s, pkt.data(), pkt.size());
}

bool MqttClient::connect(const ConnectOptions& opt, std::string* errorOut) {
    disconnect();

    const BrokerSpec spec = parseBrokerSpec(opt.broker, opt.useTls, opt.allowInsecurePlaintext);
    if (spec.rejected) {
        if (errorOut) *errorOut = spec.error;
        return false;
    }

    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        if (errorOut) *errorOut = "WSAStartup failed";
        return false;
    }
    _wsa = true;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* res = nullptr;
    if (::getaddrinfo(spec.host.c_str(), spec.port.c_str(), &hints, &res) != 0 || !res) {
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

    if (spec.tls) {
        auto tls = std::make_unique<TlsState>();
        const std::string& tlsHost = opt.tlsServerName.empty() ? spec.host : opt.tlsServerName;
        if (!tls->handshake(s, tlsHost, opt.timeoutMs, _stopping, errorOut)) {
            tls->cleanup();
            disconnect();
            return false;
        }
        _tls = std::move(tls);
    }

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
    const bool gotConnack = _tls
        ? _tls->recvExact(s, connack, 4, (std::max)(1000, opt.timeoutMs), _stopping)
        : recvExactPlain(s, connack, 4, _stopping);
    if (!gotConnack || connack[0] != 0x20 || connack[1] != 2 || connack[3] != 0) {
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
    {
        std::scoped_lock lock(_sendMu);
        _tls.reset();
    }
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
    auto readExact = [&](uint8_t* dst, std::size_t len) -> bool {
        if (_tls) return _tls->recvExact(s, dst, len, 0, _stopping);
        return recvExactPlain(s, dst, len, _stopping);
    };

    while (!_stopping.load(std::memory_order_relaxed)) {
        const auto now = std::chrono::steady_clock::now();
        if (now - lastPing >= pingEvery) {
            const std::vector<uint8_t> ping = {0xC0, 0x00};
            if (!sendPacket(ping)) break;
            lastPing = now;
        }

        if (!_tls || _tls->plainBuf.empty()) {
            WSAPOLLFD pfd{s, POLLRDNORM, 0};
            const int ready = ::WSAPoll(&pfd, 1, 250);
            if (ready < 0) break;
            if (ready == 0) continue;
            if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLRDNORM) == 0) break;
        }

        uint8_t fixedHdr = 0;
        if (!readExact(&fixedHdr, 1)) break;

        uint8_t rlBytes[4]{};
        std::size_t rlLen = 0;
        std::size_t remLen = 0;
        std::size_t mult = 1;
        bool rlOk = false;
        while (rlLen < 4) {
            if (!readExact(&rlBytes[rlLen], 1)) break;
            remLen += static_cast<std::size_t>(rlBytes[rlLen] & 0x7FU) * mult;
            const bool more = (rlBytes[rlLen] & 0x80U) != 0;
            ++rlLen;
            mult *= 128;
            if (!more) {
                rlOk = true;
                break;
            }
        }
        if (!rlOk || remLen > kMaxMqttPacketBytes) break;

        std::vector<uint8_t> body(remLen);
        if (remLen > 0 && !readExact(body.data(), remLen)) break;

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
