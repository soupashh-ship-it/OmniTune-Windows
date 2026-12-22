#include <winsock2.h>
#include <ws2tcpip.h>

#include "cast/CastMediaServer.h"

#include "core/Http.h"
#include "core/NetworkAdapters.h"
#include "core/Util.h"
#include "remote/RemoteAuth.h"

#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

namespace ot::cast {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

SOCKET sockOf(std::uintptr_t v) { return static_cast<SOCKET>(v); }

std::string randomMediaToken() {
    uint8_t bytes[16]{};
    if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string token;
    for (uint8_t b : bytes) { token += hex[b >> 4]; token += hex[b & 15]; }
    return token;
}

std::string trimExt(std::string_view ext) {
    while (!ext.empty() && ext.front() == '.') ext.remove_prefix(1);
    return ext.empty() ? std::string("bin") : std::string(ext);
}

bool sendAll(SOCKET s, const char* data, std::size_t size) {
    std::size_t off = 0;
    while (off < size) {
        const int chunk = static_cast<int>((std::min<std::size_t>)(size - off, 65536));
        const int n = ::send(s, data + off, chunk, 0);
        if (n <= 0) return false;
        off += static_cast<std::size_t>(n);
    }
    return true;
}

std::string sanitizeHeaderValue(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char ch : value) {
        if (ch != '\r' && ch != '\n' && ch != '\0') out.push_back(ch);
    }
    return out;
}

const char* httpReasonPhrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 206: return "Partial Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 416: return "Range Not Satisfiable";
        case 502: return "Bad Gateway";
        default: return "OK";
    }
}

std::string selectHostIp(std::string_view targetDeviceIp) {
    if (targetDeviceIp == "127.0.0.1") return "127.0.0.1";
    const auto adapters = ot::core::listLanAdapters();
    if (!targetDeviceIp.empty()) {
        if (const auto lastDot = targetDeviceIp.rfind('.'); lastDot != std::string_view::npos) {
            const std::string_view prefix = targetDeviceIp.substr(0, lastDot + 1);
            for (const auto& a : adapters) {
                if (a.ip.rfind(prefix, 0) == 0) return a.ip;
            }
        }
    }
    if (!adapters.empty() && !adapters.front().ip.empty()) return adapters.front().ip;
    const std::string best = ot::core::bestLanIpv4();
    return best.empty() ? std::string("127.0.0.1") : best;
}

bool transcodeToWav16(const fs::path& src, const fs::path& dst, std::string* error) {
    if (fs::exists(dst)) return true;
    const HRESULT mfHr = ::MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    struct MfGuard {
        bool ok;
        ~MfGuard() { if (ok) ::MFShutdown(); }
    } mfGuard{SUCCEEDED(mfHr)};
    if (FAILED(mfHr)) {
        if (error) *error = "MFStartup failed";
        return false;
    }

    ComPtr<IMFSourceReader> reader;
    if (FAILED(::MFCreateSourceReaderFromURL(src.wstring().c_str(), nullptr, &reader))) {
        if (error) *error = "Could not open source for WAV transcode";
        return false;
    }

    ComPtr<IMFMediaType> pcmType;
    ::MFCreateMediaType(&pcmType);
    pcmType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pcmType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcmType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr,
                                           pcmType.Get()))) {
        if (error) *error = "Could not negotiate 16-bit PCM decode";
        return false;
    }

    ComPtr<IMFMediaType> actualType;
    UINT32 channels = 2;
    UINT32 sampleRate = 44100;
    if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &actualType))) {
        actualType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        actualType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sampleRate);
    }

    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    const fs::path tempPath = dst.wstring() + L".tmp";
    std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) *error = "Could not open temp WAV path";
        return false;
    }

    uint8_t wavHdr[44]{
        'R','I','F','F', 0,0,0,0, 'W','A','V','E',
        'f','m','t',' ', 16,0,0,0, 1,0,
        static_cast<uint8_t>(channels), 0,
        static_cast<uint8_t>(sampleRate & 0xFF), static_cast<uint8_t>((sampleRate >> 8) & 0xFF),
        static_cast<uint8_t>((sampleRate >> 16) & 0xFF), static_cast<uint8_t>((sampleRate >> 24) & 0xFF),
        0,0,0,0, 0,0, 16,0,
        'd','a','t','a', 0,0,0,0
    };
    const uint32_t blockAlign = channels * 2;
    const uint32_t byteRate = sampleRate * blockAlign;
    wavHdr[28] = static_cast<uint8_t>(byteRate & 0xFF);
    wavHdr[29] = static_cast<uint8_t>((byteRate >> 8) & 0xFF);
    wavHdr[30] = static_cast<uint8_t>((byteRate >> 16) & 0xFF);
    wavHdr[31] = static_cast<uint8_t>((byteRate >> 24) & 0xFF);
    wavHdr[32] = static_cast<uint8_t>(blockAlign & 0xFF);
    wavHdr[33] = static_cast<uint8_t>((blockAlign >> 8) & 0xFF);
    out.write(reinterpret_cast<const char*>(wavHdr), sizeof(wavHdr));

    uint64_t dataBytes = 0;
    for (;;) {
        DWORD streamIdx = 0;
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &streamIdx, &flags, &ts,
                                      &sample)))
            break;
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) break;
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buf;
        if (FAILED(sample->ConvertToContiguousBuffer(&buf))) continue;
        BYTE* ptr = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len)) && ptr && len > 0) {
            out.write(reinterpret_cast<const char*>(ptr), len);
            dataBytes += len;
            buf->Unlock();
        }
        if (dataBytes > 512ULL * 1024ULL * 1024ULL) break;
    }

    const uint32_t riffLen = static_cast<uint32_t>((std::min<uint64_t>)(0xFFFFFFFFULL, dataBytes + 36ULL));
    const uint32_t dataLen = static_cast<uint32_t>((std::min<uint64_t>)(0xFFFFFFFFULL, dataBytes));
    out.seekp(4);
    out.write(reinterpret_cast<const char*>(&riffLen), 4);
    out.seekp(40);
    out.write(reinterpret_cast<const char*>(&dataLen), 4);
    out.flush();
    const bool writeOk = out.good();
    out.close();
    if (!writeOk || out.fail()) {
        fs::remove(tempPath, ec);
        if (error) *error = "Failed writing WAV cache";
        return false;
    }

    fs::rename(tempPath, dst, ec);
    if (ec) {
        fs::remove(tempPath, ec);
        if (error) *error = "Failed saving WAV cache";
        return false;
    }
    return true;
}

} // namespace

CastMediaServer::~CastMediaServer() { stop(); }

bool CastMediaServer::start(std::string_view targetDeviceIp, uint16_t preferredPort) {
    if (_state && _state->running.load()) return true;

    WSADATA wsa{};
    if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    _wsa = true;

    auto nextState = std::make_shared<SharedState>();
    nextState->token = randomMediaToken();
    nextState->hostIp = selectHostIp(targetDeviceIp);
    if (nextState->token.empty() || nextState->hostIp.empty()) { ::WSACleanup(); _wsa = false; return false; }
    const char* bindIp = nextState->hostIp.c_str();

    SOCKET s = INVALID_SOCKET;
    uint16_t boundPort = 0;
    const int attempts = 40;
    for (int i = 0; i < attempts; ++i) {
        const uint16_t p = static_cast<uint16_t>(preferredPort + i);
        s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) break;
        BOOL excl = TRUE;
        ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = ::htons(p);
        if (::inet_pton(AF_INET, bindIp, &addr.sin_addr) != 1) {
            ::closesocket(s); s = INVALID_SOCKET; break;
        }
        if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0 && ::listen(s, 16) == 0) {
            boundPort = p;
            break;
        }
        ::closesocket(s);
        s = INVALID_SOCKET;
    }
    if (s == INVALID_SOCKET) {
        ::WSACleanup();
        _wsa = false;
        return false;
    }

    u_long nb = 1;
    ::ioctlsocket(s, FIONBIO, &nb);
    _listen = static_cast<std::uintptr_t>(s);
    _port = boundPort;
    nextState->running = true;
    _state = std::move(nextState);
    _acceptThread = std::thread([this] { acceptLoop(); });
    return true;
}

void CastMediaServer::stop() {
    auto state = _state;
    if (state) state->running = false;
    if (_acceptThread.joinable()) _acceptThread.join();
    if (_listen != ~std::uintptr_t{0}) {
        ::closesocket(sockOf(_listen));
        _listen = ~std::uintptr_t{0};
    }
    if (state) {
        {
            std::scoped_lock lock(state->mutex);
            for (const std::uintptr_t rawSock : state->clientSockets) {
                ::shutdown(sockOf(rawSock), SD_BOTH);
            }
        }
        const ULONGLONG deadline = ::GetTickCount64() + 2000;
        while (state->activeClients.load() > 0 && ::GetTickCount64() < deadline) {
            ::Sleep(10);
        }
        {
            std::scoped_lock lock(state->mutex);
            state->items.clear();
        }
    }
    _port = 0;
    if (_wsa && (!state || state->activeClients.load() == 0)) {
        ::WSACleanup();
        _wsa = false;
    }
}

std::string CastMediaServer::hostIp() const {
    auto state = _state;
    if (!state) return {};
    std::scoped_lock lock(state->mutex);
    return state->hostIp;
}

void CastMediaServer::retireItems() {
    auto state = _state;
    if (!state) return;
    std::scoped_lock lock(state->mutex);
    state->items.clear();
    state->itemOrder.clear();
}

std::string CastMediaServer::publishFile(const fs::path& localPath, std::string_view mime, std::string_view ext) {
    auto state = _state;
    if (!state) return {};
    const std::string key = std::to_string(_nextId.fetch_add(1)) + "." + trimExt(ext);
    PublishedItem item;
    item.localPath = localPath;
    item.contentType = mime.empty() ? "audio/mp4" : std::string(mime);
    item.isLocal = true;
    std::string host;
    std::string token;
    {
        std::scoped_lock lock(state->mutex);
        // Keep a bounded window so pre-queuing the next track never evicts the currently playing URL.
        while (state->itemOrder.size() >= SharedState::kMaxPublishedItems) {
            state->items.erase(state->itemOrder.front());
            state->itemOrder.erase(state->itemOrder.begin());
        }
        state->items[key] = std::move(item);
        state->itemOrder.push_back(key);
        host = state->hostIp;
        token = state->token;
    }
    return "http://" + host + ":" + std::to_string(_port.load()) + "/" + token + "/" + key;
}

bool CastMediaServer::publishTranscodedWav(const fs::path& sourcePath, const fs::path& wavCachePath,
                                           std::string* urlOut, std::string* error) {
    auto state = _state;
    if (!state) return false;
    if (!transcodeToWav16(sourcePath, wavCachePath, error)) return false;
    const std::string key = std::to_string(_nextId.fetch_add(1)) + ".wav";
    PublishedItem item;
    item.localPath = wavCachePath;
    item.contentType = "audio/wav";
    item.isLocal = true;
    item.isTranscodedWav = true;
    std::string host;
    std::string token;
    {
        std::scoped_lock lock(state->mutex);
        while (state->itemOrder.size() >= SharedState::kMaxPublishedItems) {
            state->items.erase(state->itemOrder.front());
            state->itemOrder.erase(state->itemOrder.begin());
        }
        state->items[key] = std::move(item);
        state->itemOrder.push_back(key);
        host = state->hostIp;
        token = state->token;
    }
    if (urlOut) *urlOut = "http://" + host + ":" + std::to_string(_port.load()) + "/" + token + "/" + key;
    return true;
}

std::string CastMediaServer::publishRemoteProxy(std::string_view remoteUrl, std::string_view mime, std::string_view ext) {
    auto state = _state;
    if (!state) return {};
    const std::string key = std::to_string(_nextId.fetch_add(1)) + "." + trimExt(ext);
    PublishedItem item;
    item.remoteUrl = std::string(remoteUrl);
    item.contentType = mime.empty() ? "audio/mp4" : std::string(mime);
    item.isLocal = false;
    std::string host;
    std::string token;
    {
        std::scoped_lock lock(state->mutex);
        while (state->itemOrder.size() >= SharedState::kMaxPublishedItems) {
            state->items.erase(state->itemOrder.front());
            state->itemOrder.erase(state->itemOrder.begin());
        }
        state->items[key] = std::move(item);
        state->itemOrder.push_back(key);
        host = state->hostIp;
        token = state->token;
    }
    return "http://" + host + ":" + std::to_string(_port.load()) + "/" + token + "/" + key;
}

void CastMediaServer::acceptLoop() {
    auto state = _state;
    if (!state) return;
    while (state->running.load()) {
        SOCKET ls = sockOf(_listen);
        if (ls == INVALID_SOCKET) break;
        WSAPOLLFD pfd{ls, POLLRDNORM, 0};
        if (::WSAPoll(&pfd, 1, 100) <= 0) continue;
        SOCKET cs = ::accept(ls, nullptr, nullptr);
        if (cs == INVALID_SOCKET) continue;
        bool reservedSlot = false;
        int currentClients = state->activeClients.load(std::memory_order_acquire);
        while (currentClients < 16) {
            if (state->activeClients.compare_exchange_weak(currentClients, currentClients + 1,
                                                           std::memory_order_acq_rel, std::memory_order_acquire)) {
                reservedSlot = true;
                break;
            }
        }
        if (!reservedSlot) {
            ::closesocket(cs);
            continue;
        }
        const std::uintptr_t rawCs = static_cast<std::uintptr_t>(cs);
        {
            std::scoped_lock lock(state->mutex);
            if (!state->running.load()) {
                state->activeClients.fetch_sub(1, std::memory_order_acq_rel);
                ::closesocket(cs);
                break;
            }
            state->clientSockets.insert(rawCs);
        }
        try {
            std::thread([state, rawCs] {
                handleClient(state, rawCs);
                state->activeClients.fetch_sub(1, std::memory_order_acq_rel);
            }).detach();
        } catch (...) {
            {
                std::scoped_lock lock(state->mutex);
                state->clientSockets.erase(rawCs);
            }
            ::closesocket(cs);
            state->activeClients.fetch_sub(1, std::memory_order_acq_rel);
        }
    }
}

void CastMediaServer::handleClient(std::shared_ptr<SharedState> state, std::uintptr_t rawSock) {
    SOCKET s = sockOf(rawSock);
    struct ClientSockGuard {
        std::shared_ptr<SharedState> state;
        std::uintptr_t raw;
        SOCKET s;
        ~ClientSockGuard() {
            if (state) {
                std::scoped_lock lock(state->mutex);
                state->clientSockets.erase(raw);
            }
            ::closesocket(s);
        }
    } guard{state, rawSock, s};
    if (!state) return;
    DWORD timeout = 8000;
    ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    ::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    u_long blocking = 0;
    ::ioctlsocket(s, FIONBIO, &blocking);

    std::string reqBuf;
    char chunk[4096];
    const ULONGLONG headerDeadline = ::GetTickCount64() + 8000;
    while (reqBuf.find("\r\n\r\n") == std::string::npos && reqBuf.size() < 16384) {
        if (::GetTickCount64() >= headerDeadline) return;
        const int n = ::recv(s, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        reqBuf.append(chunk, static_cast<std::size_t>(n));
    }
    const std::size_t hdrEnd = reqBuf.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        return;
    }

    const std::string_view head(reqBuf.data(), hdrEnd);
    const std::size_t lineEnd = head.find("\r\n");
    const std::string_view reqLine = lineEnd == std::string_view::npos ? head : head.substr(0, lineEnd);
    const std::size_t sp1 = reqLine.find(' ');
    const std::size_t sp2 = sp1 == std::string_view::npos ? sp1 : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        return;
    }
    const std::string_view method = reqLine.substr(0, sp1);
    if (method != "GET" && method != "HEAD") {
        const char* r405 = "HTTP/1.1 405 Method Not Allowed\r\nAllow: GET, HEAD\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r405, std::strlen(r405));
        return;
    }
    std::string_view target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    if (const std::size_t q = target.find('?'); q != std::string_view::npos) target = target.substr(0, q);

    std::string rangeHdr;
    std::string hostHdr;
    std::size_t hPos = lineEnd == std::string_view::npos ? head.size() : lineEnd + 2;
    while (hPos < head.size()) {
        std::size_t next = head.find("\r\n", hPos);
        if (next == std::string_view::npos) next = head.size();
        const std::string_view hline = head.substr(hPos, next - hPos);
        if (hline.size() > 6 && _strnicmp(hline.data(), "range:", 6) == 0) {
            rangeHdr = sanitizeHeaderValue(hline.substr(6));
            while (!rangeHdr.empty() && rangeHdr.front() == ' ') rangeHdr.erase(rangeHdr.begin());
        } else if (hline.size() > 5 && _strnicmp(hline.data(), "host:", 5) == 0) {
            hostHdr = sanitizeHeaderValue(hline.substr(5));
            while (!hostHdr.empty() && hostHdr.front() == ' ') hostHdr.erase(hostHdr.begin());
            while (!hostHdr.empty() && hostHdr.back() == ' ') hostHdr.pop_back();
        }
        hPos = next + 2;
    }
    std::string expectedHost;
    {
        std::scoped_lock lock(state->mutex);
        expectedHost = state->hostIp;
    }
    std::string hostName = hostHdr;
    if (const auto colon = hostName.find(':'); colon != std::string::npos) {
        hostName.resize(colon);
    }
    if (expectedHost.empty() || hostHdr.empty() || _stricmp(hostName.c_str(), expectedHost.c_str()) != 0) {
        const char* r400 = "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r400, std::strlen(r400));
        return;
    }

    if (target.empty() || target.front() != '/') {
        const char* r404 = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r404, std::strlen(r404));
        return;
    }
    const std::size_t secondSlash = target.find('/', 1);
    if (secondSlash == std::string_view::npos ||
        !ot::remote::constantTimeEquals(target.substr(1, secondSlash - 1), state->token)) {
        const char* r404 = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r404, std::strlen(r404));
        return;
    }
    const std::string key(target.substr(secondSlash + 1));
    PublishedItem item;
    bool found = false;
    {
        std::scoped_lock lock(state->mutex);
        if (const auto it = state->items.find(key); it != state->items.end()) {
            item = it->second;
            found = true;
        }
    }
    if (!found) {
        const char* r404 = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r404, std::strlen(r404));
        return;
    }

    const bool headOnly = (method == "HEAD");
    const std::string dlnaFeat = item.isTranscodedWav
                                     ? "DLNA.ORG_OP=01;DLNA.ORG_CI=1;DLNA.ORG_FLAGS=01700000000000000000000000000000"
                                     : "DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";

    if (item.isLocal) {
        std::error_code ec;
        if (!fs::is_regular_file(item.localPath, ec)) {
            const char* r404 = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            sendAll(s, r404, std::strlen(r404));
            return;
        }
        const int64_t total = static_cast<int64_t>(fs::file_size(item.localPath, ec));
        int64_t start = 0;
        int64_t end = total - 1;
        bool partial = false;
        auto parseNonNegInt64 = [](std::string_view sv, int64_t& out) {
            if (sv.empty()) return false;
            int64_t v = 0;
            const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v);
            if (ec != std::errc{} || ptr != sv.data() + sv.size() || v < 0) return false;
            out = v;
            return true;
        };
        if (rangeHdr.rfind("bytes=", 0) == 0) {
            const std::string spec = rangeHdr.substr(6);
            const std::size_t dash = spec.find('-');
            if (dash != std::string::npos) {
                const std::string a = spec.substr(0, dash);
                const std::string b = spec.substr(dash + 1);
                int64_t parsedA = 0;
                int64_t parsedB = 0;
                if (a.empty() && !b.empty()) {
                    if (parseNonNegInt64(b, parsedB) && parsedB > 0) {
                        start = (std::max<int64_t>)(0, total - parsedB);
                        partial = true;
                    } else {
                        start = -1;
                    }
                } else if (!a.empty()) {
                    if (parseNonNegInt64(a, parsedA)) {
                        start = parsedA;
                        if (!b.empty()) {
                            if (parseNonNegInt64(b, parsedB)) end = (std::min)(total - 1, parsedB);
                            else end = -1;
                        }
                        partial = true;
                    } else {
                        start = -1;
                    }
                }
            }
        }
        if (total <= 0 || start < 0 || start >= total || end < start) {
            std::string r416 = "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" +
                               std::to_string((std::max<int64_t>)(0, total)) + "\r\nConnection: close\r\n\r\n";
            sendAll(s, r416.data(), r416.size());
            return;
        }

        const int64_t len = end - start + 1;
        std::string resp = partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
        resp += "Content-Type: " + sanitizeHeaderValue(item.contentType) + "\r\n";
        resp += "Accept-Ranges: bytes\r\n";
        resp += "transferMode.dlna.org: Streaming\r\n";
        resp += "contentFeatures.dlna.org: " + dlnaFeat + "\r\n";
        if (partial) {
            resp += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" +
                    std::to_string(total) + "\r\n";
        }
        resp += "Content-Length: " + std::to_string(len) + "\r\nConnection: close\r\n\r\n";
        if (sendAll(s, resp.data(), resp.size()) && !headOnly) {
            std::ifstream in(item.localPath, std::ios::binary);
            if (in) {
                in.seekg(start);
                std::vector<char> ioBuf(65536);
                int64_t rem = len;
                while (rem > 0 && state->running.load()) {
                    const std::streamsize want = static_cast<std::streamsize>((std::min<int64_t>)(rem, 65536));
                    in.read(ioBuf.data(), want);
                    const std::streamsize got = in.gcount();
                    if (got <= 0) break;
                    if (!sendAll(s, ioBuf.data(), static_cast<std::size_t>(got))) break;
                    rem -= got;
                }
            }
        }
        return;
    }

    // Remote proxy path through SSRF-guarded HttpClient
    std::vector<std::pair<std::string, std::string>> fwdHeaders;
    if (!rangeHdr.empty()) fwdHeaders.emplace_back("Range", rangeHdr);
    bool hdrSent = false;
    bool aborted = false;
    std::string err;
    ot::core::HttpClient::get().stream(
        item.remoteUrl, fwdHeaders,
        [&](const ot::core::HttpStreamInfo& info) {
            const int status = info.status > 0 ? info.status : 200;
            std::string resp = "HTTP/1.1 " + std::to_string(status) + " " + httpReasonPhrase(status) + "\r\n";
            const std::string ctype = sanitizeHeaderValue(info.contentType.empty() ? item.contentType : info.contentType);
            resp += "Content-Type: " + ctype + "\r\n";
            resp += "Accept-Ranges: bytes\r\n";
            resp += "transferMode.dlna.org: Streaming\r\n";
            resp += "contentFeatures.dlna.org: " + dlnaFeat + "\r\n";
            if (status == 206 && !info.contentRange.empty()) {
                resp += "Content-Range: " + sanitizeHeaderValue(info.contentRange) + "\r\n";
            }
            if (info.contentLength >= 0) resp += "Content-Length: " + std::to_string(info.contentLength) + "\r\n";
            resp += "Connection: close\r\n\r\n";
            hdrSent = sendAll(s, resp.data(), resp.size());
            return hdrSent && !headOnly;
        },
        [&](std::span<const uint8_t> data) {
            if (!sendAll(s, reinterpret_cast<const char*>(data.data()), data.size())) {
                aborted = true;
                return false;
            }
            return !aborted;
        },
        [&] { return !state->running.load() || aborted; }, &err);
    if (!hdrSent) {
        const char* r502 = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        sendAll(s, r502, std::strlen(r502));
    }
}

} // namespace ot::cast
