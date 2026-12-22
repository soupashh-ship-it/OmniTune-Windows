#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <security.h>
#include <schannel.h>
#include <wincrypt.h>
#include <bcrypt.h>
#pragma comment(lib, "crypt32.lib")

#include "cast/CastRenderer.h"

#include "audio/StreamResolver.h"
#include "core/Log.h"
#include "core/Util.h"
#include "remote/RemoteAuth.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cmath>
#include <fstream>
#include <limits>

namespace ot::cast {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

constexpr const char* kTag = "Cast";
constexpr const char* kNsConnection = "urn:x-cast:com.google.cast.tp.connection";
constexpr const char* kNsHeartbeat = "urn:x-cast:com.google.cast.tp.heartbeat";
constexpr const char* kNsReceiver = "urn:x-cast:com.google.cast.receiver";
constexpr const char* kNsMedia = "urn:x-cast:com.google.cast.media";
constexpr const char* kDefaultReceiverAppId = "CC1AD845";

std::string mimeFromExt(const fs::path& p) {
    std::string ext = ot::core::toUtf8(p.extension().wstring());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".flac") return "audio/flac";
    if (ext == ".wav") return "audio/wav";
    if (ext == ".ogg" || ext == ".opus") return "audio/ogg";
    if (ext == ".webm") return "audio/webm";
    return "audio/mp4";
}

bool validStringField(const json& obj, const char* key) {
    return !obj.contains(key) || obj.at(key).is_string();
}

bool validStatus(const json& doc) {
    if (!doc.is_object() || !doc.contains("type") || !doc["type"].is_string()) return false;
    const auto& type = doc["type"].get_ref<const std::string&>();
    if (type == "RECEIVER_STATUS") {
        if (!doc.contains("status") || !doc["status"].is_object()) return false;
        const auto& st = doc["status"];
        if (st.contains("volume")) {
            const auto& v = st["volume"];
            if (!v.is_object()) return false;
            if (v.contains("level")) {
                if (!v["level"].is_number()) return false;
                const double level = v["level"].get<double>();
                if (!std::isfinite(level) || level < 0 || level > 1) return false;
            }
        }
        if (st.contains("applications")) {
            if (!st["applications"].is_array()) return false;
            for (const auto& app : st["applications"])
                if (!app.is_object() || !validStringField(app, "appId") || !validStringField(app, "transportId"))
                    return false;
        }
    } else if (type == "MEDIA_STATUS") {
        if (!doc.contains("status") || !doc["status"].is_array()) return false;
        for (const auto& ms : doc["status"]) {
            if (!ms.is_object() || !validStringField(ms, "playerState") || !validStringField(ms, "idleReason"))
                return false;
            if (ms.contains("mediaSessionId")) {
                const auto& id = ms["mediaSessionId"];
                if (!id.is_number_integer() || (id.is_number_unsigned() &&
                    id.get<uint64_t>() > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()))) return false;
            }
            if (ms.contains("currentTime")) {
                if (!ms["currentTime"].is_number()) return false;
                const double seconds = ms["currentTime"].get<double>();
                if (!std::isfinite(seconds) || seconds < 0 || seconds > 1e12) return false;
            }
        }
    }
    return true;
}

// Minimal Schannel TLS client wrapper over WinSock2 supporting self-signed Chromecast device certificates.
class CastTlsSocket {
public:
    CastTlsSocket() {
        SecInvalidateHandle(&_cred);
        SecInvalidateHandle(&_ctx);
    }
    ~CastTlsSocket() { close(); }
    CastTlsSocket(const CastTlsSocket&) = delete;
    CastTlsSocket& operator=(const CastTlsSocket&) = delete;

    bool connect(const std::string& ip, int port, int timeoutMs) {
        WSADATA wsa{};
        if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        _wsa = true;

        const SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) {
            close();
            return false;
        }
        _sock.store(sock, std::memory_order_release);
        DWORD tv = static_cast<DWORD>(timeoutMs);
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = ::htons(static_cast<uint16_t>(port > 0 ? port : 8009));
        if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
            close();
            return false;
        }
        if (::connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            close();
            return false;
        }

        SCHANNEL_CRED cred{};
        cred.dwVersion = SCHANNEL_CRED_VERSION;
        cred.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;
        TimeStamp ts{};
        const SECURITY_STATUS cs = ::AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND, nullptr, &cred, nullptr, nullptr, &_cred, &ts);
        if (cs != SEC_E_OK) {
            close();
            return false;
        }
        _hasCred = true;

        if (!handshake(ot::core::toWide(ip))) {
            close();
            return false;
        }
        if (::QueryContextAttributesW(&_ctx, SECPKG_ATTR_STREAM_SIZES, &_sizes) != SEC_E_OK) {
            close();
            return false;
        }
        return true;
    }

    std::string peerFingerprint() const {
        PCCERT_CONTEXT cert = nullptr;
        if (::QueryContextAttributesW(const_cast<CtxtHandle*>(&_ctx), SECPKG_ATTR_REMOTE_CERT_CONTEXT, &cert) != SEC_E_OK ||
            !cert) return {};
        BYTE digest[32]{};
        DWORD size = sizeof(digest);
        const BOOL ok = ::CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, cert->pbCertEncoded,
                                                 cert->cbCertEncoded, digest, &size);
        ::CertFreeCertificateContext(cert);
        if (!ok || size != sizeof(digest)) return {};
        constexpr char hex[] = "0123456789abcdef";
        std::string result;
        for (BYTE byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
        return result;
    }

    bool writePlain(const uint8_t* data, std::size_t size) {
        if (!_hasCtx) return false;
        std::size_t off = 0;
        while (off < size) {
            const std::size_t chunk = (std::min<std::size_t>)(size - off, _sizes.cbMaximumMessage);
            std::vector<uint8_t> pkt(_sizes.cbHeader + chunk + _sizes.cbTrailer);
            std::memcpy(pkt.data() + _sizes.cbHeader, data + off, chunk);

            SecBuffer bufs[4]{};
            bufs[0] = { _sizes.cbHeader, SECBUFFER_STREAM_HEADER, pkt.data() };
            bufs[1] = { static_cast<unsigned long>(chunk), SECBUFFER_DATA, pkt.data() + _sizes.cbHeader };
            bufs[2] = { _sizes.cbTrailer, SECBUFFER_STREAM_TRAILER, pkt.data() + _sizes.cbHeader + chunk };
            bufs[3] = { 0, SECBUFFER_EMPTY, nullptr };
            SecBufferDesc desc{ SECBUFFER_VERSION, 4, bufs };
            if (::EncryptMessage(&_ctx, 0, &desc, 0) != SEC_E_OK) return false;

            const std::size_t wireLen =
                static_cast<std::size_t>(bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer);
            std::size_t sent = 0;
            while (sent < wireLen) {
                const int n = ::send(_sock, reinterpret_cast<const char*>(pkt.data() + sent),
                                     static_cast<int>(wireLen - sent), 0);
                if (n <= 0) return false;
                sent += static_cast<std::size_t>(n);
            }
            off += chunk;
        }
        return true;
    }

    bool readExactPlain(uint8_t* out, std::size_t need) {
        std::size_t got = 0;
        while (got < need) {
            if (!_plainBuf.empty()) {
                const std::size_t take = (std::min)(need - got, _plainBuf.size());
                std::memcpy(out + got, _plainBuf.data(), take);
                _plainBuf.erase(_plainBuf.begin(), _plainBuf.begin() + static_cast<std::ptrdiff_t>(take));
                got += take;
                continue;
            }
            if (!pumpDecrypt()) return false;
        }
        return true;
    }

    void shutdownIo() {
        const SOCKET sock = _sock.load(std::memory_order_acquire);
        if (sock != INVALID_SOCKET) {
            ::shutdown(sock, SD_BOTH);
        }
    }

    void close() {
        const SOCKET sock = _sock.exchange(INVALID_SOCKET, std::memory_order_acq_rel);
        if (sock != INVALID_SOCKET) {
            ::shutdown(sock, SD_BOTH);
            ::closesocket(sock);
        }
        if (_hasCtx) {
            ::DeleteSecurityContext(&_ctx);
            SecInvalidateHandle(&_ctx);
            _hasCtx = false;
        }
        if (_hasCred) {
            ::FreeCredentialsHandle(&_cred);
            SecInvalidateHandle(&_cred);
            _hasCred = false;
        }
        if (_wsa) {
            ::WSACleanup();
            _wsa = false;
        }
        _encBuf.clear();
        _plainBuf.clear();
    }

private:
    bool handshake(const std::wstring& host) {
        constexpr DWORD reqFlags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                                   ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                                   ISC_REQ_MANUAL_CRED_VALIDATION;
        DWORD outFlags = 0;
        TimeStamp ts{};

        SecBuffer initOut{ 0, SECBUFFER_TOKEN, nullptr };
        SecBufferDesc initDesc{ SECBUFFER_VERSION, 1, &initOut };
        SECURITY_STATUS st = ::InitializeSecurityContextW(
            &_cred, nullptr, const_cast<LPWSTR>(host.c_str()), reqFlags, 0, SECURITY_NATIVE_DREP, nullptr, 0, &_ctx,
            &initDesc, &outFlags, &ts);
        if (st != SEC_I_CONTINUE_NEEDED && st != SEC_E_OK) return false;
        _hasCtx = true;

        if (initOut.pvBuffer && initOut.cbBuffer > 0) {
            const bool sent = rawSendAll(static_cast<const uint8_t*>(initOut.pvBuffer), initOut.cbBuffer);
            ::FreeContextBuffer(initOut.pvBuffer);
            if (!sent) return false;
        }

        std::vector<uint8_t> inRaw;
        constexpr std::size_t kMaxHandshakeBytes = 64 * 1024;
        while (st == SEC_I_CONTINUE_NEEDED || st == SEC_E_INCOMPLETE_MESSAGE) {
            uint8_t chunk[8192];
            const SOCKET sock = _sock.load(std::memory_order_acquire);
            const int n = sock == INVALID_SOCKET ? 0 : ::recv(sock, reinterpret_cast<char*>(chunk), sizeof(chunk), 0);
            if (n <= 0) return false;
            if (inRaw.size() + static_cast<std::size_t>(n) > kMaxHandshakeBytes) return false;
            inRaw.insert(inRaw.end(), chunk, chunk + n);

            while (!inRaw.empty()) {
                SecBuffer inBufs[2]{};
                inBufs[0] = { static_cast<unsigned long>(inRaw.size()), SECBUFFER_TOKEN, inRaw.data() };
                inBufs[1] = { 0, SECBUFFER_EMPTY, nullptr };
                SecBufferDesc inDesc{ SECBUFFER_VERSION, 2, inBufs };

                SecBuffer outBuf{ 0, SECBUFFER_TOKEN, nullptr };
                SecBufferDesc outDesc{ SECBUFFER_VERSION, 1, &outBuf };
                st = ::InitializeSecurityContextW(
                    &_cred, &_ctx, const_cast<LPWSTR>(host.c_str()), reqFlags, 0, SECURITY_NATIVE_DREP, &inDesc, 0,
                    nullptr, &outDesc, &outFlags, &ts);

                if (outBuf.pvBuffer && outBuf.cbBuffer > 0) {
                    const bool ok = rawSendAll(static_cast<const uint8_t*>(outBuf.pvBuffer), outBuf.cbBuffer);
                    ::FreeContextBuffer(outBuf.pvBuffer);
                    if (!ok) return false;
                }

                if (st == SEC_E_INCOMPLETE_MESSAGE) break;
                if (inBufs[1].BufferType == SECBUFFER_EXTRA && inBufs[1].cbBuffer > 0) {
                    const std::size_t rem = inBufs[1].cbBuffer;
                    inRaw.erase(inRaw.begin(), inRaw.end() - static_cast<std::ptrdiff_t>(rem));
                } else {
                    inRaw.clear();
                }

                if (st == SEC_E_OK) {
                    if (!inRaw.empty()) _encBuf.insert(_encBuf.end(), inRaw.begin(), inRaw.end());
                    return true;
                }
                if (st != SEC_I_CONTINUE_NEEDED) return false;
            }
        }
        return st == SEC_E_OK;
    }

    bool pumpDecrypt() {
        for (;;) {
            if (!_encBuf.empty()) {
                SecBuffer bufs[4]{};
                bufs[0] = { static_cast<unsigned long>(_encBuf.size()), SECBUFFER_DATA, _encBuf.data() };
                bufs[1] = { 0, SECBUFFER_EMPTY, nullptr };
                bufs[2] = { 0, SECBUFFER_EMPTY, nullptr };
                bufs[3] = { 0, SECBUFFER_EMPTY, nullptr };
                SecBufferDesc desc{ SECBUFFER_VERSION, 4, bufs };
                const SECURITY_STATUS st = ::DecryptMessage(&_ctx, &desc, 0, nullptr);
                if (st == SEC_E_OK) {
                    std::vector<uint8_t> extra;
                    for (const auto& b : bufs) {
                        if (b.BufferType == SECBUFFER_DATA && b.pvBuffer && b.cbBuffer > 0) {
                            const auto* p = static_cast<const uint8_t*>(b.pvBuffer);
                            _plainBuf.insert(_plainBuf.end(), p, p + b.cbBuffer);
                        } else if (b.BufferType == SECBUFFER_EXTRA && b.pvBuffer && b.cbBuffer > 0) {
                            const auto* p = static_cast<const uint8_t*>(b.pvBuffer);
                            extra.assign(p, p + b.cbBuffer);
                        }
                    }
                    _encBuf = std::move(extra);
                    if (!_plainBuf.empty()) return true;
                    continue;
                }
                if (st != SEC_E_INCOMPLETE_MESSAGE) return false;
            }

            uint8_t chunk[8192];
            constexpr std::size_t kMaxEncBufBytes = 2 * 1024 * 1024;
            const SOCKET sock = _sock.load(std::memory_order_acquire);
            const int n = sock == INVALID_SOCKET ? 0 : ::recv(sock, reinterpret_cast<char*>(chunk), sizeof(chunk), 0);
            if (n <= 0) return false;
            if (_encBuf.size() + static_cast<std::size_t>(n) > kMaxEncBufBytes) return false;
            _encBuf.insert(_encBuf.end(), chunk, chunk + n);
        }
    }

    bool rawSendAll(const uint8_t* data, std::size_t size) {
        std::size_t off = 0;
        while (off < size) {
            const SOCKET sock = _sock.load(std::memory_order_acquire);
            const int n = sock == INVALID_SOCKET
                              ? 0
                              : ::send(sock, reinterpret_cast<const char*>(data + off), static_cast<int>(size - off), 0);
            if (n <= 0) return false;
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

    std::atomic<SOCKET> _sock{INVALID_SOCKET};
    bool _wsa = false;
    CredHandle _cred{};
    CtxtHandle _ctx{};
    bool _hasCred = false;
    bool _hasCtx = false;
    SecPkgContext_StreamSizes _sizes{};
    std::vector<uint8_t> _encBuf;
    std::vector<uint8_t> _plainBuf;
};

} // namespace

bool matchesCastCertificatePin(std::string_view fingerprint, std::string_view approved) {
    if (fingerprint.size() != 64 || fingerprint != approved) return false;
    return std::all_of(fingerprint.begin(), fingerprint.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

bool isValidCastStatusMessage(std::string_view payload) {
    const auto doc = json::parse(payload, nullptr, false);
    return validStatus(doc);
}

struct CastingService::Impl {
    fs::path cacheDir;
    std::mutex lifecycleMu;
    mutable std::mutex mu;
    std::optional<CastDevice> device;
    CastStatus status;
    std::optional<CastTrack> currentTrack;
    std::string queuedNextTrackId;

    std::atomic<bool> cancel{false};
    std::atomic<int> loadedGen{0};
    std::atomic<int> requestId{1};
    std::mutex sendMu;
    std::string mediaTransportId;
    int64_t mediaSessionId = 0;

    std::shared_ptr<CastTlsSocket> tls;
    std::thread readerThread;
    std::thread heartbeatThread;
    std::thread pollThread;

    ResolveStreamFn resolveStreamFn;
    SoapFn soapFn;

    SoapAnswer sendSoap(std::string_view controlUrl, std::string_view serviceType, std::string_view action,
                        const std::vector<std::pair<std::string, std::string>>& args) {
        if (soapFn) return soapFn(controlUrl, serviceType, action, args);
        if (controlUrl.empty()) return {false, {}, "No control URL"};
        const std::string env = buildSoapEnvelope(serviceType, action, args);
        const std::string soapAction = std::string(serviceType) + "#" + std::string(action);
        const auto resp = lanHttpRequest("POST", controlUrl, "text/xml; charset=\"utf-8\"", soapAction, env, 4000);
        if (resp.body.empty()) return {false, {}, resp.error.empty() ? "Empty SOAP reply" : resp.error};
        return parseSoapAnswer(resp.body);
    }

    bool sendCast(std::string_view src, std::string_view dst, std::string_view ns, std::string_view jsonText) {
        const auto wire = encodeCastMessage(src, dst, ns, jsonText);
        std::scoped_lock lock(sendMu);
        if (!tls) return false;
        return tls->writePlain(wire.data(), wire.size());
    }

    bool sendMediaCommand(std::string_view type, std::optional<double> currentTimeSec = std::nullopt) {
        std::string transport;
        int64_t sid = 0;
        {
            std::scoped_lock lock(mu);
            transport = mediaTransportId;
            sid = mediaSessionId;
        }
        if (transport.empty() || sid == 0) return false;
        const int rid = requestId.fetch_add(1);
        json body = {{"type", type}, {"mediaSessionId", sid}, {"requestId", rid}};
        if (currentTimeSec.has_value()) body["currentTime"] = *currentTimeSec;
        return sendCast("sender-0", transport, kNsMedia, body.dump());
    }
};

CastingService::CastingService(fs::path cacheDir) : _impl(std::make_unique<Impl>()) {
    _impl->cacheDir = std::move(cacheDir);
}

CastingService::~CastingService() { disconnect(false); }

std::vector<CastDevice> CastingService::discover(int timeoutMs) const { return _discovery.discover(timeoutMs); }

void CastingService::setResolveStreamForTests(ResolveStreamFn fn) {
    std::scoped_lock lock(_impl->mu);
    _impl->resolveStreamFn = std::move(fn);
}

void CastingService::setSoapTransportForTests(SoapFn fn) {
    std::scoped_lock lock(_impl->mu);
    _impl->soapFn = std::move(fn);
}

bool CastingService::isConnected() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->device.has_value() && _impl->status.connected;
}

std::optional<CastDevice> CastingService::activeDevice() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->device;
}

CastStatus CastingService::status() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->status;
}

bool CastingService::connect(const CastDevice& device, const CastTrack* initialTrack, int64_t startMs, bool autoplay,
                             std::string* errorOut) {
    bool notifyConnected = false;
    std::unique_lock lifecycleLock(_impl->lifecycleMu);
    disconnectLocked(false);
    {
        std::scoped_lock lock(_impl->mu);
        _impl->device = device;
        _impl->status.connected = true;
        _impl->status.state = CastPlayState::Idle;
        _impl->status.positionMs = startMs;
        _impl->mediaTransportId.clear();
        _impl->mediaSessionId = 0;
        _impl->cancel.store(false);
    }

    auto cleanupFail = [&](std::string msg) {
        lifecycleLock.unlock();
        disconnect(false);
        if (errorOut) *errorOut = msg;
        if (onToast) onToast(msg, true);
        return false;
    };

    if (!_server.start(device.ip)) {
        return cleanupFail("Failed to start local Cast media server");
    }

    if (device.kind == "cast") {
        auto tls = std::make_shared<CastTlsSocket>();
        if (!tls->connect(device.ip, device.port > 0 ? device.port : 8009, 4000)) {
            return cleanupFail("Could not reach Chromecast '" + device.name + "'");
        }
        // Cast v2 uses rotating self-signed leaves. Until DeviceAuth is supported,
        // require explicit per-device fingerprint approval on first use and on
        // every rotation. Never send commands on an unapproved connection.
        const std::string fingerprint = tls->peerFingerprint();
        const std::string deviceHash = ot::remote::sha256Hex(device.id);
        const fs::path pinDir = _impl->cacheDir / L"cast-trust";
        const fs::path pinPath = pinDir / (deviceHash.size() == 64 ? ot::core::toWide(deviceHash) : L"invalid");
        std::string previous;
        if (deviceHash.size() == 64 && !_impl->cacheDir.empty()) {
            std::ifstream input(pinPath);
            std::getline(input, previous);
        }
        bool trusted = !fingerprint.empty() && deviceHash.size() == 64 && !_impl->cacheDir.empty() &&
                       matchesCastCertificatePin(fingerprint, previous);
        if (!trusted && !fingerprint.empty() && deviceHash.size() == 64 && !_impl->cacheDir.empty() &&
            onTrustCertificate && onTrustCertificate(device, fingerprint, !previous.empty())) {
            std::error_code ec;
            fs::create_directories(pinDir, ec);
            if (!ec) {
                const fs::path tmpPath = pinPath.wstring() + L".tmp";
                std::ofstream output(tmpPath, std::ios::binary | std::ios::trunc);
                output << fingerprint << '\n';
                output.flush();
                const bool wrote = output.good();
                output.close();
                if (wrote && ::MoveFileExW(tmpPath.c_str(), pinPath.c_str(),
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                    trusted = true;
                } else {
                    fs::remove(tmpPath, ec);
                }
            }
        }
        if (!trusted) {
            return cleanupFail("Cast certificate is untrusted or changed. Re-pair to approve its fingerprint.");
        }
        {
            std::scoped_lock lock(_impl->sendMu);
            _impl->tls = tls;
        }
        _impl->sendCast("sender-0", "receiver-0", kNsConnection, "{\"type\":\"CONNECT\"}");
        _impl->sendCast("sender-0", "receiver-0", kNsReceiver,
                        json({{"type", "GET_STATUS"}, {"requestId", _impl->requestId.fetch_add(1)}}).dump());

        _impl->heartbeatThread = std::thread([this] {
            while (!_impl->cancel.load()) {
                for (int i = 0; i < 50 && !_impl->cancel.load(); ++i) ::Sleep(100);
                if (_impl->cancel.load()) break;
                _impl->sendCast("sender-0", "receiver-0", kNsHeartbeat, "{\"type\":\"PING\"}");
            }
        });

        _impl->readerThread = std::thread([this, tls] {
          try {
            uint8_t hdr[4]{};
            while (!_impl->cancel.load()) {
                if (!tls->readExactPlain(hdr, 4)) break;
                const uint32_t len = (static_cast<uint32_t>(hdr[0]) << 24) | (static_cast<uint32_t>(hdr[1]) << 16) |
                                     (static_cast<uint32_t>(hdr[2]) << 8) | static_cast<uint32_t>(hdr[3]);
                if (len == 0 || len > 1048576U) break;
                std::vector<uint8_t> body(len);
                if (!tls->readExactPlain(body.data(), len)) break;
                const auto msg = decodeCastMessage(body.data(), body.size());
                if (!msg) continue;

                const json doc = json::parse(msg->payload, nullptr, false);
                if (!validStatus(doc)) continue;
                const std::string type = doc.value("type", std::string{});
                if (msg->ns == kNsHeartbeat && type == "PING") {
                    _impl->sendCast("sender-0", "receiver-0", kNsHeartbeat, "{\"type\":\"PONG\"}");
                } else if (msg->ns == kNsReceiver && type == "RECEIVER_STATUS" && doc.contains("status")) {
                    const auto& st = doc["status"];
                    {
                        std::scoped_lock lock(_impl->mu);
                        if (st.contains("volume") && st["volume"].contains("level")) {
                            _impl->status.volumePercent = std::clamp(
                                static_cast<int>(std::llround(st["volume"]["level"].get<double>() * 100.0)), 0, 100);
                        }
                        if (st.contains("applications") && st["applications"].is_array()) {
                            for (const auto& app : st["applications"]) {
                                if (app.value("appId", std::string{}) == kDefaultReceiverAppId &&
                                    app.contains("transportId")) {
                                    _impl->mediaTransportId = app.value("transportId", std::string{});
                                }
                            }
                        }
                    }
                    if (onChanged) onChanged();
                } else if (msg->ns == kNsMedia && type == "MEDIA_STATUS" && doc.contains("status") &&
                           doc["status"].is_array()) {
                    bool ended = false;
                    {
                        std::scoped_lock lock(_impl->mu);
                        for (const auto& ms : doc["status"]) {
                            if (ms.contains("mediaSessionId")) _impl->mediaSessionId = ms.value("mediaSessionId", int64_t{0});
                            if (ms.contains("currentTime") && ms["currentTime"].is_number()) {
                                _impl->status.positionMs =
                                    static_cast<int64_t>(ms["currentTime"].get<double>() * 1000.0);
                            }
                            const std::string pState = ms.value("playerState", std::string{});
                            const std::string idle = ms.value("idleReason", std::string{});
                            if (pState == "PLAYING") _impl->status.state = CastPlayState::Playing;
                            else if (pState == "PAUSED") _impl->status.state = CastPlayState::Paused;
                            else if (pState == "BUFFERING") _impl->status.state = CastPlayState::Loading;
                            else _impl->status.state = CastPlayState::Idle;

                            if (pState == "IDLE" && idle == "FINISHED") {
                                _impl->status.state = CastPlayState::Ended;
                                ended = true;
                            }
                        }
                    }
                    if (ended && onTrackEnded) onTrackEnded();
                    if (onChanged) onChanged();
                }
            }
          } catch (...) {
            try { ot::core::Log::warn(kTag, "Cast reader failed"); } catch (...) {}
          }
          _impl->cancel.store(true);
          {
              std::scoped_lock lock(_impl->sendMu);
              if (_impl->tls) _impl->tls->shutdownIo();
          }
          {
              std::scoped_lock lock(_impl->mu);
              _impl->status.connected = false;
          }
          if (onChanged) onChanged();
        });
    } else {
        if (!device.renderingControlUrl.empty()) {
            const auto volAns = _impl->sendSoap(device.renderingControlUrl, kRenderingControlService, "GetVolume",
                                                {{"InstanceID", "0"}, {"Channel", "Master"}});
            const std::string cv = volAns.get("CurrentVolume");
            if (!cv.empty()) {
                std::scoped_lock lock(_impl->mu);
                _impl->status.volumePercent = std::clamp(std::atoi(cv.c_str()), 0, 100);
            }
        }
        _impl->pollThread = std::thread([this, device] {
            while (!_impl->cancel.load()) {
                for (int i = 0; i < 10 && !_impl->cancel.load(); ++i) ::Sleep(100);
                if (_impl->cancel.load()) break;
                const auto trAns = _impl->sendSoap(device.avTransportUrl, kAvTransportService, "GetTransportInfo",
                                                   {{"InstanceID", "0"}});
                if (!trAns.ok) continue;
                const auto posAns = _impl->sendSoap(device.avTransportUrl, kAvTransportService, "GetPositionInfo",
                                                    {{"InstanceID", "0"}});
                bool ended = false;
                {
                    std::scoped_lock lock(_impl->mu);
                    if (posAns.ok) {
                        const int64_t ms = parseHms(posAns.get("RelTime"));
                        if (ms >= 0) _impl->status.positionMs = ms;
                    }
                    const std::string ts = trAns.get("CurrentTransportState");
                    const CastPlayState prev = _impl->status.state;
                    if (ts == "PLAYING") _impl->status.state = CastPlayState::Playing;
                    else if (ts == "PAUSED_PLAYBACK") _impl->status.state = CastPlayState::Paused;
                    else if (ts == "TRANSITIONING") _impl->status.state = CastPlayState::Loading;
                    else _impl->status.state = CastPlayState::Idle;

                    if (prev == CastPlayState::Playing && _impl->status.state == CastPlayState::Idle &&
                        _impl->status.durationMs > 0 && _impl->status.positionMs + 5000 >= _impl->status.durationMs) {
                        _impl->status.state = CastPlayState::Ended;
                        ended = true;
                    }
                }
                if (ended && onTrackEnded) onTrackEnded();
                if (onChanged) onChanged();
            }
        });
    }

    notifyConnected = true;
    lifecycleLock.unlock();
    if (notifyConnected && onChanged) onChanged();
    if (initialTrack) return playTrack(*initialTrack, startMs, autoplay);
    return true;
}

bool CastingService::playTrack(const CastTrack& track, int64_t startMs, bool autoplay) {
    const auto dev = activeDevice();
    if (!dev || !_server.running()) return false;
    const int gen = _impl->loadedGen.fetch_add(1) + 1;
    _server.retireItems();
    {
        std::scoped_lock lock(_impl->mu);
        _impl->currentTrack = track;
        _impl->queuedNextTrackId.clear();
        _impl->status.state = CastPlayState::Loading;
        _impl->status.positionMs = startMs;
        _impl->status.durationMs = track.durationMs;
    }
    if (onChanged) onChanged();

    std::string mediaUrl;
    std::string mime = "audio/mp4";
    std::error_code ec;
    if (track.isRadio && !track.streamUrl.empty()) {
        mediaUrl = track.streamUrl;
        mime = "audio/mpeg";
    } else if (!track.localPath.empty() && fs::exists(track.localPath, ec)) {
        mime = mimeFromExt(track.localPath);
        mediaUrl = _server.publishFile(track.localPath, mime, track.localPath.extension().string());
    } else if (!track.videoId.empty()) {
        ResolvedAudio res;
        if (_impl->resolveStreamFn) {
            res = _impl->resolveStreamFn(track.videoId);
        } else {
            ot::audio::StreamResolver resolver;
            const auto r = resolver.resolve(track.videoId, true);
            res.ok = r.ok;
            res.url = r.url;
            res.mimeType = r.mimeType;
        }
        if (!res.ok || res.url.empty() || gen != _impl->loadedGen.load()) return false;
        mime = res.mimeType.empty() ? "audio/mp4" : res.mimeType;
        const std::string ext = mime.find("webm") != std::string::npos ? "webm" : "m4a";
        mediaUrl = _server.publishRemoteProxy(res.url, mime, ext);
    } else {
        return false;
    }

    if (dev->kind == "cast") {
        std::string transport;
        {
            std::scoped_lock lock(_impl->mu);
            transport = _impl->mediaTransportId;
        }
        if (transport.empty()) {
            const int rid = _impl->requestId.fetch_add(1);
            _impl->sendCast("sender-0", "receiver-0", kNsReceiver,
                            json({{"type", "LAUNCH"}, {"appId", kDefaultReceiverAppId}, {"requestId", rid}}).dump());
            for (int i = 0; i < 30 && transport.empty() && !_impl->cancel.load(); ++i) {
                ::Sleep(150);
                std::scoped_lock lock(_impl->mu);
                transport = _impl->mediaTransportId;
            }
        }
        if (transport.empty() || gen != _impl->loadedGen.load() || _impl->cancel.load()) return false;

        _impl->sendCast("sender-0", transport, kNsConnection, "{\"type\":\"CONNECT\"}");
        json meta = {
            {"metadataType", 3},
            {"title", track.title},
            {"artist", track.artist},
            {"albumName", track.album},
        };
        if (!track.coverUrl.empty()) meta["images"] = json::array({{{"url", track.coverUrl}}});
        json media = {
            {"contentId", mediaUrl},
            {"contentType", mime},
            {"streamType", track.isRadio ? "LIVE" : "BUFFERED"},
            {"metadata", std::move(meta)},
        };
        if (track.durationMs > 0) media["duration"] = static_cast<double>(track.durationMs) / 1000.0;
        const json payload = {
            {"type", "LOAD"},
            {"requestId", _impl->requestId.fetch_add(1)},
            {"autoplay", autoplay},
            {"currentTime", static_cast<double>(startMs) / 1000.0},
            {"media", std::move(media)},
        };
        return _impl->sendCast("sender-0", transport, kNsMedia, payload.dump());
    }

    // DLNA / Sonos UPnP load with 16-bit WAV transcode fallback on codec rejection
    const std::string meta =
        buildDidlLite(track.title, track.artist, track.album, track.coverUrl, mediaUrl, mime, track.durationMs,
                      track.isRadio);
    auto setAns = _impl->sendSoap(dev->avTransportUrl, kAvTransportService, "SetAVTransportURI",
                                  {{"InstanceID", "0"}, {"CurrentURI", mediaUrl}, {"CurrentURIMetaData", meta}});
    if (!setAns.ok && !track.isRadio && mime != "audio/wav" && !track.localPath.empty() && fs::exists(track.localPath, ec)) {
        const fs::path cacheRoot = _impl->cacheDir.empty() ? track.localPath.parent_path() : _impl->cacheDir;
        const std::string key = ot::remote::sha256Hex(ot::core::toUtf8(track.localPath.wstring())).substr(0, 12);
        const fs::path wavFile = cacheRoot / ot::core::toWide("cast_" + key + ".wav");
        std::string wavUrl;
        if (_server.publishTranscodedWav(track.localPath, wavFile, &wavUrl)) {
            const std::string wavMeta = buildDidlLite(track.title, track.artist, track.album, track.coverUrl, wavUrl,
                                                      "audio/wav", track.durationMs, false);
            setAns = _impl->sendSoap(dev->avTransportUrl, kAvTransportService, "SetAVTransportURI",
                                     {{"InstanceID", "0"}, {"CurrentURI", wavUrl}, {"CurrentURIMetaData", wavMeta}});
        }
    }
    if (!setAns.ok) return false;
    if (startMs > 2000) {
        (void)_impl->sendSoap(dev->avTransportUrl, kAvTransportService, "Seek",
                              {{"InstanceID", "0"}, {"Unit", "REL_TIME"}, {"Target", formatHms(startMs)}});
    }
    if (autoplay) {
        (void)_impl->sendSoap(dev->avTransportUrl, kAvTransportService, "Play", {{"InstanceID", "0"}, {"Speed", "1"}});
    }
    {
        std::scoped_lock lock(_impl->mu);
        _impl->status.state = autoplay ? CastPlayState::Playing : CastPlayState::Paused;
    }
    if (onChanged) onChanged();
    return true;
}

bool CastingService::queueNextTrack(const CastTrack& nextTrack) {
    const auto dev = activeDevice();
    if (!dev || !_server.running() || dev->kind == "cast" || dev->avTransportUrl.empty()) return false;
    if (nextTrack.isRadio) return false;

    std::string mediaUrl;
    std::string mime = "audio/mp4";
    std::error_code ec;
    if (!nextTrack.localPath.empty() && fs::exists(nextTrack.localPath, ec)) {
        mime = mimeFromExt(nextTrack.localPath);
        mediaUrl = _server.publishFile(nextTrack.localPath, mime, nextTrack.localPath.extension().string());
    } else if (!nextTrack.videoId.empty()) {
        ResolvedAudio res;
        if (_impl->resolveStreamFn) {
            res = _impl->resolveStreamFn(nextTrack.videoId);
        } else {
            ot::audio::StreamResolver resolver;
            const auto r = resolver.resolve(nextTrack.videoId, true);
            res.ok = r.ok;
            res.url = r.url;
            res.mimeType = r.mimeType;
        }
        if (!res.ok || res.url.empty()) return false;
        mime = res.mimeType.empty() ? "audio/mp4" : res.mimeType;
        const std::string ext = mime.find("webm") != std::string::npos ? "webm" : "m4a";
        mediaUrl = _server.publishRemoteProxy(res.url, mime, ext);
    } else {
        return false;
    }

    const std::string meta = buildDidlLite(nextTrack.title, nextTrack.artist, nextTrack.album, nextTrack.coverUrl,
                                           mediaUrl, mime, nextTrack.durationMs, false);
    const auto ans = _impl->sendSoap(dev->avTransportUrl, kAvTransportService, "SetNextAVTransportURI",
                                     {{"InstanceID", "0"}, {"NextURI", mediaUrl}, {"NextURIMetaData", meta}});
    if (!ans.ok) return false;
    {
        std::scoped_lock lock(_impl->mu);
        _impl->queuedNextTrackId = nextTrack.id.empty() ? nextTrack.videoId : nextTrack.id;
    }
    if (onChanged) onChanged();
    return true;
}

std::string CastingService::queuedNextTrackId() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->queuedNextTrackId;
}

CastingService::LocalHandoffState CastingService::handoffToThisComputer() {
    LocalHandoffState handoff;
    {
        std::scoped_lock lock(_impl->mu);
        if (_impl->device.has_value() && _impl->currentTrack.has_value()) {
            handoff.active = true;
            handoff.track = *_impl->currentTrack;
            handoff.positionMs = (std::max<int64_t>)(0, _impl->status.positionMs);
            handoff.wasPlaying = _impl->status.state == CastPlayState::Playing ||
                                 _impl->status.state == CastPlayState::Loading;
        }
    }
    if (handoff.active) disconnect(true);
    return handoff;
}

bool CastingService::togglePause() {
    const auto dev = activeDevice();
    if (!dev) return false;
    bool pause = false;
    {
        std::scoped_lock lock(_impl->mu);
        pause = _impl->status.state == CastPlayState::Playing;
    }
    bool ok = false;
    if (dev->kind == "cast") {
        ok = _impl->sendMediaCommand(pause ? "PAUSE" : "PLAY");
    } else {
        const auto ans = _impl->sendSoap(
            dev->avTransportUrl, kAvTransportService, pause ? "Pause" : "Play",
            pause ? std::vector<std::pair<std::string, std::string>>{{"InstanceID", "0"}}
                  : std::vector<std::pair<std::string, std::string>>{{"InstanceID", "0"}, {"Speed", "1"}});
        ok = ans.ok;
    }
    if (ok) {
        std::scoped_lock lock(_impl->mu);
        _impl->status.state = pause ? CastPlayState::Paused : CastPlayState::Playing;
    }
    if (onChanged) onChanged();
    return ok;
}

bool CastingService::seek(int64_t ms) {
    const auto dev = activeDevice();
    if (!dev) return false;
    bool ok = false;
    if (dev->kind == "cast") {
        ok = _impl->sendMediaCommand("SEEK", static_cast<double>((std::max<int64_t>)(0, ms)) / 1000.0);
    } else {
        ok = _impl->sendSoap(dev->avTransportUrl, kAvTransportService, "Seek",
                             {{"InstanceID", "0"}, {"Unit", "REL_TIME"}, {"Target", formatHms(ms)}})
                 .ok;
    }
    if (ok) {
        std::scoped_lock lock(_impl->mu);
        _impl->status.positionMs = (std::max<int64_t>)(0, ms);
    }
    if (onChanged) onChanged();
    return ok;
}

bool CastingService::setVolume(int percent) {
    const auto dev = activeDevice();
    if (!dev) return false;
    percent = std::clamp(percent, 0, 100);
    bool ok = false;
    if (dev->kind == "cast") {
        ok = _impl->sendCast(
            "sender-0", "receiver-0", kNsReceiver,
            json({{"type", "SET_VOLUME"},
                  {"volume", {{"level", static_cast<double>(percent) / 100.0}}},
                  {"requestId", _impl->requestId.fetch_add(1)}})
                .dump());
    } else if (!dev->renderingControlUrl.empty()) {
        ok = _impl->sendSoap(dev->renderingControlUrl, kRenderingControlService, "SetVolume",
                             {{"InstanceID", "0"}, {"Channel", "Master"}, {"DesiredVolume", std::to_string(percent)}})
                 .ok;
    }
    if (ok) {
        std::scoped_lock lock(_impl->mu);
        _impl->status.volumePercent = percent;
    }
    if (onChanged) onChanged();
    return ok;
}

void CastingService::disconnectLocked(bool stopDevicePlayback) {
    _impl->cancel.store(true);
    const auto dev = activeDevice();
    if (dev && stopDevicePlayback) {
        if (dev->kind == "cast") {
            _impl->sendCast("sender-0", "receiver-0", kNsReceiver,
                            json({{"type", "STOP"}, {"requestId", _impl->requestId.fetch_add(1)}}).dump());
        } else {
            (void)_impl->sendSoap(dev->avTransportUrl, kAvTransportService, "Stop", {{"InstanceID", "0"}});
        }
    }
    std::shared_ptr<CastTlsSocket> tlsToClose;
    {
        std::scoped_lock lock(_impl->sendMu);
        tlsToClose = _impl->tls;
        if (tlsToClose) tlsToClose->shutdownIo();
    }
    if (_impl->heartbeatThread.joinable()) _impl->heartbeatThread.join();
    if (_impl->readerThread.joinable()) _impl->readerThread.join();
    if (_impl->pollThread.joinable()) _impl->pollThread.join();
    {
        std::scoped_lock lock(_impl->sendMu);
        tlsToClose = std::move(_impl->tls);
    }
    if (tlsToClose) tlsToClose->close();
    {
        std::scoped_lock lock(_impl->mu);
        _impl->mediaTransportId.clear();
        _impl->mediaSessionId = 0;
        _impl->device.reset();
        _impl->status.connected = false;
        _impl->status.state = CastPlayState::Idle;
    }
    _server.stop();
}

void CastingService::disconnect(bool stopDevicePlayback) {
    {
        std::scoped_lock lifecycleLock(_impl->lifecycleMu);
        disconnectLocked(stopDevicePlayback);
    }
    if (onChanged) onChanged();
}

} // namespace ot::cast
