// Tests for the phone remote HTTP/SSE server: DPAPI remote.dat pairing & eviction, throttle backoff,
// HTTP/1.1 request parser/pipelining/limits, DNS-rebinding Host guard, dynamic /theme.css + embedded assets,
// Nayuki QR matrix generation, and live 127.0.0.1 loopback TCP + SSE streaming + dropDevice().
#include <winsock2.h>
#include <ws2tcpip.h>

#include "TestHarness.h"
#include "core/Resources.h"
#include "remote/RemoteApi.h"
#include "remote/RemoteAuth.h"
#include "remote/RemoteHttp.h"
#include "remote/RemoteServer.h"
#include "remote/RemoteState.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using nlohmann::json;

struct TempDir {
    fs::path path;
    explicit TempDir(const wchar_t* tag) {
        wchar_t tmp[MAX_PATH]{};
        ::GetTempPathW(MAX_PATH, tmp);
        const auto tick = static_cast<unsigned long long>(::GetTickCount64());
        path = fs::path(tmp) / (std::wstring(L"ot-remote-test-") + tag + L"-" + std::to_wstring(::GetCurrentProcessId()) +
                                L"-" + std::to_wstring(tick));
        std::error_code ec;
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string readRawBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class SocketClient {
public:
    SocketClient() = default;
    ~SocketClient() { close(); }
    SocketClient(const SocketClient&) = delete;
    SocketClient& operator=(const SocketClient&) = delete;

    bool connectLoopback(uint16_t port) {
        _s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (_s == INVALID_SOCKET) return false;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = ::htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(_s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            close();
            return false;
        }
        return true;
    }

    bool sendAll(std::string_view data) {
        std::size_t off = 0;
        while (off < data.size()) {
            const int n = ::send(_s, data.data() + off, static_cast<int>(data.size() - off), 0);
            if (n <= 0) return false;
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

    bool recvUntil(std::string& buffer, std::string_view needle, int timeoutMs = 3000) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (buffer.find(needle) == std::string::npos) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return false;
            const int remMs =
                static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(_s, &rfds);
            timeval tv{remMs / 1000, (remMs % 1000) * 1000};
            const int ready = ::select(0, &rfds, nullptr, nullptr, &tv);
            if (ready <= 0) return false;
            char chunk[4096];
            const int n = ::recv(_s, chunk, sizeof(chunk), 0);
            if (n <= 0) return false;
            buffer.append(chunk, static_cast<std::size_t>(n));
        }
        return true;
    }

    bool waitEof(int timeoutMs = 2000) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto now = std::chrono::steady_clock::now();
            const int remMs =
                static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(_s, &rfds);
            timeval tv{remMs / 1000, (remMs % 1000) * 1000};
            const int ready = ::select(0, &rfds, nullptr, nullptr, &tv);
            if (ready <= 0) return false;
            char buf[512];
            const int n = ::recv(_s, buf, sizeof(buf), 0);
            if (n == 0) return true;
            if (n < 0) return false;
        }
        return false;
    }

    std::string recvHttpResponse(std::string& buffer, int timeoutMs = 3000) {
        if (!recvUntil(buffer, "\r\n\r\n", timeoutMs)) return {};
        const std::size_t hdrEnd = buffer.find("\r\n\r\n");
        std::size_t contentLen = 0;
        const std::string hdrs = buffer.substr(0, hdrEnd);
        for (const std::string_view key : {"content-length:", "Content-Length:"}) {
            if (const std::size_t p = hdrs.find(key); p != std::string::npos) {
                contentLen = std::stoull(hdrs.substr(p + key.size()));
                break;
            }
        }
        const std::size_t total = hdrEnd + 4 + contentLen;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (buffer.size() < total) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) return {};
            const int remMs =
                static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(_s, &rfds);
            timeval tv{remMs / 1000, (remMs % 1000) * 1000};
            if (::select(0, &rfds, nullptr, nullptr, &tv) <= 0) return {};
            char chunk[4096];
            const int n = ::recv(_s, chunk, sizeof(chunk), 0);
            if (n <= 0) return {};
            buffer.append(chunk, static_cast<std::size_t>(n));
        }
        std::string resp = buffer.substr(0, total);
        buffer.erase(0, total);
        return resp;
    }

    void close() {
        if (_s != INVALID_SOCKET) {
            ::closesocket(_s);
            _s = INVALID_SOCKET;
        }
    }

private:
    SOCKET _s = INVALID_SOCKET;
};

void testRemoteAuthAndDeviceStore() {
    using namespace ot::remote;

    const std::string t1 = randomToken(16);
    const std::string t2 = randomToken(16);
    EXPECT(!t1.empty());
    EXPECT(t1 != t2);
    EXPECT_EQ(sha256Hex("abc"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    EXPECT(constantTimeEquals("secret-token", "secret-token"));
    EXPECT(!constantTimeEquals("secret-token", "secret-tokem"));
    EXPECT(!constantTimeEquals("secret-token", "secret"));

    EXPECT_EQ(deviceNameFromUserAgent("Mozilla/5.0 (iPhone; CPU iPhone OS 17_4 like Mac OS X) AppleWebKit/605.1.15"),
              std::string("iPhone \xC2\xB7 Safari"));
    EXPECT_EQ(deviceNameFromUserAgent("Mozilla/5.0 (Linux; Android 14; Pixel 8)"), std::string("Android"));
    EXPECT_EQ(deviceNameFromUserAgent("Mozilla/5.0 (Linux; Android 14; Pixel 8) Chrome/124.0"),
              std::string("Android \xC2\xB7 Chrome"));
    EXPECT(deviceNameFromUserAgent("").empty());

    TempDir tmp(L"auth");
    const fs::path datPath = tmp.path / L"remote.dat";

    std::string initialSecret;
    std::string pairedToken;
    std::string pairedId;
    {
        DeviceStore store(datPath);
        store.load();
        initialSecret = store.pairingSecret();
        EXPECT(!initialSecret.empty());
        EXPECT(fs::exists(datPath));

        const std::string rawDat = readRawBytes(datPath);
        EXPECT(!rawDat.empty());
        EXPECT(rawDat.find(initialSecret) == std::string::npos); // DPAPI encrypted on disk

        EXPECT(!store.pair("wrong-secret", "Phone", 1000).has_value());
        auto p = store.pair(initialSecret, "iPhone", 1000);
        EXPECT(p.has_value());
        pairedToken = p->token;
        pairedId = p->device.id;
        EXPECT_EQ(pairedId.size(), std::size_t{16});
        EXPECT(readRawBytes(datPath).find(pairedToken) == std::string::npos);

        auto authed = store.authenticate(pairedToken, 1020);
        EXPECT(authed.has_value());
        EXPECT_EQ(authed->id, pairedId);
        store.saveIfDirty(1100, 60);
    }

    // Reload from encrypted DPAPI file
    {
        DeviceStore reloaded(datPath);
        reloaded.load();
        EXPECT_EQ(reloaded.pairingSecret(), initialSecret);
        auto authed = reloaded.authenticate(pairedToken, 1200);
        EXPECT(authed.has_value());
        EXPECT_EQ(authed->name, std::string("iPhone"));

        // Rotating pairing secret rejects old secret for new pairs while keeping paired tokens valid
        reloaded.rotateSecret();
        EXPECT(reloaded.pairingSecret() != initialSecret);
        EXPECT(!reloaded.pair(initialSecret, "OldSecret", 1300).has_value());
        EXPECT(reloaded.authenticate(pairedToken, 1300).has_value());

        // Evict oldest device when exceeding kMaxDevices (16)
        std::vector<std::string> ids;
        ids.push_back(pairedId);
        for (int i = 0; i < 16; ++i) {
            auto p = reloaded.pair(reloaded.pairingSecret(), "Device-" + std::to_string(i), 2000 + i);
            EXPECT(p.has_value());
            ids.push_back(p->device.id);
        }
        EXPECT_EQ(reloaded.devices().size(), DeviceStore::kMaxDevices);
        EXPECT(!reloaded.authenticate(pairedToken, 2100).has_value()); // oldest device evicted

        EXPECT(reloaded.revoke(ids.back()));
        EXPECT(!reloaded.revoke("nonexistent"));
        EXPECT_EQ(reloaded.devices().size(), DeviceStore::kMaxDevices - 1);
    }

    // Throttle backoff
    Throttle::Config cfg;
    cfg.maxFailures = 3;
    cfg.windowMs = 10'000;
    cfg.blockMs = 5'000;
    cfg.maxBlockMs = 20'000;
    Throttle throttle(cfg);
    throttle.failure("192.168.1.50", 100);
    throttle.failure("192.168.1.50", 200);
    EXPECT(!throttle.blocked("192.168.1.50", 250));
    throttle.failure("192.168.1.50", 300);
    int64_t retryMs = 0;
    EXPECT(throttle.blocked("192.168.1.50", 400, &retryMs));
    EXPECT(retryMs > 4000);
    throttle.success("192.168.1.50");
    EXPECT(!throttle.blocked("192.168.1.50", 400));
}

void testRemoteHttpParserAndSerializer() {
    using namespace ot::remote;

    // Pipelined keep-alive GET + POST
    const std::string pipeline =
        "GET /api/search?q=hello%20world+jazz HTTP/1.1\r\nHost: 127.0.0.1:48484\r\nX-Custom: abc\r\n\r\n"
        "POST /api/cmd HTTP/1.1\r\nHost: 127.0.0.1:48484\r\nContent-Length: 16\r\nConnection: close\r\n\r\n"
        "{\"cmd\":\"toggle\"}";
    Request r1;
    const auto p1 = parseRequest(pipeline, r1);
    EXPECT_EQ(p1.status, ParseStatus::Done);
    EXPECT_EQ(r1.method, std::string("GET"));
    EXPECT_EQ(r1.path, std::string("/api/search"));
    EXPECT_EQ(r1.param("q"), std::string("hello world jazz"));
    EXPECT_EQ(r1.headerValue("x-custom"), std::string("abc"));
    EXPECT(r1.keepAlive());

    Request r2;
    const auto p2 = parseRequest(std::string_view(pipeline).substr(p1.consumed), r2);
    EXPECT_EQ(p2.status, ParseStatus::Done);
    EXPECT_EQ(r2.method, std::string("POST"));
    EXPECT_EQ(r2.path, std::string("/api/cmd"));
    EXPECT_EQ(r2.body, std::string("{\"cmd\":\"toggle\"}"));
    EXPECT(!r2.keepAlive());
    EXPECT_EQ(p1.consumed + p2.consumed, pipeline.size());

    // Partial request returns Incomplete
    Request rInc;
    EXPECT_EQ(parseRequest("GET / HTTP/1.1\r\nHost: localhost\r\n", rInc).status, ParseStatus::Incomplete);

    // Limits & errors
    Request rErr;
    EXPECT_EQ(parseRequest("BADREQUESTLINE\r\n\r\n", rErr).error, 400);
    EXPECT_EQ(parseRequest("GET / HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\n\r\n", rErr).error, 501);
    EXPECT_EQ(parseRequest("GET / HTTP/2.0\r\nHost: localhost\r\n\r\n", rErr).error, 505);
    EXPECT_EQ(parseRequest("POST /api/cmd HTTP/1.1\r\nHost: localhost\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\nabcd",
                           rErr)
                  .error,
              400);
    Limits tight;
    tight.maxTargetBytes = 8;
    EXPECT_EQ(parseRequest("GET /0123456789 HTTP/1.1\r\nHost: localhost\r\n\r\n", rErr, tight).error, 414);
    Limits tinyBody;
    tinyBody.maxBodyBytes = 4;
    EXPECT_EQ(parseRequest("POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 10\r\n\r\n0123456789", rErr, tinyBody)
                  .error,
              413);

    // Serializer + HEAD stripping + security headers
    Response resp = Response::json(200, "{\"ok\":true}");
    const std::string fullWire = serialize(resp, true, false);
    const std::string headWire = serialize(resp, false, true);
    EXPECT(fullWire.find("HTTP/1.1 200 OK\r\n") == 0);
    EXPECT(fullWire.find("X-Content-Type-Options: nosniff\r\n") != std::string::npos);
    EXPECT(fullWire.find("Referrer-Policy: no-referrer\r\n") != std::string::npos);
    EXPECT(fullWire.find("{\"ok\":true}") != std::string::npos);
    EXPECT(headWire.find("{\"ok\":true}") == std::string::npos);
    EXPECT(headWire.find("Connection: close\r\n") != std::string::npos);

    // SSE helpers + percentDecode NUL safety
    EXPECT(sseHead().find("text/event-stream") != std::string::npos);
    EXPECT_EQ(sseEvent("pos", "{\"p\":12}"), std::string("event: pos\ndata: {\"p\":12}\n\n"));
    EXPECT_EQ(sseComment("ping"), std::string(": ping\n\n"));
    std::string decoded;
    EXPECT(!percentDecode("foo%00bar", false, decoded));
    EXPECT(percentDecode("a%20b+c", true, decoded));
    EXPECT_EQ(decoded, std::string("a b c"));
}

void testRemoteApiRouterAndEmbeddedAssets() {
    using namespace ot::remote;

    // Host DNS-rebinding guard
    EXPECT(allowedHost("127.0.0.1:48484"));
    EXPECT(allowedHost("192.168.1.42:48484"));
    EXPECT(allowedHost("localhost:48484"));
    EXPECT(allowedHost("[::1]:48484"));
    EXPECT(!allowedHost("[::1]junk"));
    EXPECT(!allowedHost("127.0.0.1:0"));
    EXPECT(!allowedHost("127.0.0.1:70000"));
    EXPECT(!allowedHost("evil.com:48484"));
    EXPECT(!allowedHost("attacker.localhost:48484"));
    EXPECT(!allowedHost("192.168.1.42.evil.com:48484"));
    EXPECT(!allowedHost("127.0.0.1:notaport"));

    TempDir tmp(L"api");
    DeviceStore store(tmp.path / L"remote.dat");
    store.load();

    Router::Config cfg;
    cfg.asset = [](std::wstring_view path) { return ot::core::resources::load(path); };
    cfg.strings = [] { return buildRemoteI18nJson(); };
    cfg.state = [] { return std::string("{\"v\":1,\"status\":\"idle\"}"); };

    Throttle::Config tcfg;
    tcfg.maxFailures = 2;
    tcfg.blockMs = 5000;
    Router router(store, cfg, tcfg);

    auto makeGet = [](const std::string& path, const std::string& host = "192.168.1.10:48484") {
        Request r;
        r.method = "GET";
        r.path = path;
        r.target = path;
        r.headers.push_back({"host", host});
        return r;
    };

    // Host rejection
    {
        auto out = router.handle(makeGet("/", "evil.com:48484"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(out.response.status, 403);
    }

    // Embedded /, /app.js, /theme.css + ETag 304, /icons/play.svg, /fonts/..., traversal guard
    {
        auto root = router.handle(makeGet("/"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(root.response.status, 200);
        EXPECT(root.response.body.find("OmniTune") != std::string::npos);
        bool hasCsp = false;
        for (const auto& h : root.response.headers) {
            if (h.name == "Content-Security-Policy") hasCsp = true;
        }
        EXPECT(hasCsp);

        auto js = router.handle(makeGet("/app.js"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(js.response.status, 200);
        EXPECT(!js.response.body.empty());

        auto css = router.handle(makeGet("/theme.css"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(css.response.status, 200);
        EXPECT(css.response.body.find(":root{color-scheme:dark;") != std::string::npos);
        EXPECT(css.response.body.find("prefers-color-scheme: light") != std::string::npos);
        std::string etag;
        for (const auto& h : css.response.headers) {
            if (h.name == "ETag") etag = h.value;
        }
        EXPECT(!etag.empty());

        Request cssCached = makeGet("/theme.css");
        cssCached.headers.push_back({"if-none-match", etag});
        auto css304 = router.handle(cssCached, "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(css304.response.status, 304);

        EXPECT_EQ(router.handle(makeGet("/icons/play.svg"), "192.168.1.99", 1000, 1000, {}).response.status, 200);
        EXPECT_EQ(router.handle(makeGet("/fonts/BricolageGrotesque.ttf"), "192.168.1.99", 1000, 1000, {}).response.status,
                  200);
        EXPECT_EQ(router.handle(makeGet("/icons/..%2Ffoo.svg"), "192.168.1.99", 1000, 1000, {}).response.status, 404);
    }

    // /api/i18n
    {
        auto i18n = router.handle(makeGet("/api/i18n"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(i18n.response.status, 200);
        const json j = json::parse(i18n.response.body, nullptr, false);
        EXPECT(j.is_object() && j.contains("lang") && j.contains("s") && j["s"].is_object() &&
               j["s"].contains("tabNow") && j["s"].contains("codeLabel"));
    }

    // Auth / 401 / 429 throttle / pair / state / unpair
    {
        auto unauth = router.handle(makeGet("/api/state"), "192.168.1.99", 1000, 1000, {});
        EXPECT_EQ(unauth.response.status, 401);

        Request badPair = makeGet("/api/pair");
        badPair.method = "POST";
        badPair.headers.push_back({"content-type", "application/json"});
        badPair.body = "{\"secret\":\"wrong\"}";
        EXPECT_EQ(router.handle(badPair, "192.168.1.55", 1000, 1000, {}).response.status, 403);
        EXPECT_EQ(router.handle(badPair, "192.168.1.55", 1010, 1000, {}).response.status, 403);
        auto throttled = router.handle(badPair, "192.168.1.55", 1020, 1000, {});
        EXPECT_EQ(throttled.response.status, 429);

        Request nonJsonPair = makeGet("/api/pair");
        nonJsonPair.method = "POST";
        nonJsonPair.headers.push_back({"content-type", "text/plain"});
        nonJsonPair.body = json({{"secret", store.pairingSecret()}}).dump();
        EXPECT_EQ(router.handle(nonJsonPair, "192.168.1.58", 1000, 1000, {}).response.status, 415);

        Request crossSitePair = makeGet("/api/pair");
        crossSitePair.method = "POST";
        crossSitePair.headers.push_back({"content-type", "application/json"});
        crossSitePair.headers.push_back({"sec-fetch-site", "cross-site"});
        crossSitePair.body = json({{"secret", store.pairingSecret()}}).dump();
        EXPECT_EQ(router.handle(crossSitePair, "192.168.1.59", 1000, 1000, {}).response.status, 403);

        Request goodPair = makeGet("/api/pair");
        goodPair.method = "POST";
        goodPair.headers.push_back({"content-type", "application/json"});
        goodPair.headers.push_back({"user-agent", "Mozilla/5.0 (iPhone; CPU iPhone OS 17_4)"});
        goodPair.body = json({{"secret", store.pairingSecret()}}).dump();
        auto pairedResp = router.handle(goodPair, "192.168.1.60", 2000, 1001, {});
        EXPECT_EQ(pairedResp.response.status, 200);
        const json pj = json::parse(pairedResp.response.body, nullptr, false);
        const std::string token = pj["token"].get<std::string>();

        Request authState = makeGet("/api/state");
        authState.headers.push_back({"authorization", "Bearer " + token});
        EXPECT_EQ(router.handle(authState, "192.168.1.60", 2100, 1002, {}).response.status, 200);

        // Paired bearer token stays usable even when the same peer IP is throttled from bad /api/pair guesses,
        // and valid bearer requests must not clear the pairing throttle lockout.
        EXPECT_EQ(router.handle(badPair, "192.168.1.60", 2110, 1002, {}).response.status, 403);
        EXPECT_EQ(router.handle(badPair, "192.168.1.60", 2120, 1002, {}).response.status, 403);
        EXPECT_EQ(router.handle(badPair, "192.168.1.60", 2130, 1002, {}).response.status, 429);
        EXPECT_EQ(router.handle(authState, "192.168.1.60", 2140, 1002, {}).response.status, 200);
        EXPECT_EQ(router.handle(badPair, "192.168.1.60", 2150, 1002, {}).response.status, 429);

        // 8-char manual pairing code is strictly single-use.
        const std::string oneTimeCode = store.rotatePairingCode(1002, 600);
        EXPECT(!oneTimeCode.empty());
        EXPECT(store.pair(oneTimeCode, "FirstCodePhone", 1002).has_value());
        EXPECT(!store.pair(oneTimeCode, "ReplayedCodePhone", 1002).has_value());

        Request unpair = makeGet("/api/unpair");
        unpair.method = "POST";
        unpair.headers.push_back({"authorization", "Bearer " + token});
        EXPECT_EQ(router.handle(unpair, "192.168.1.60", 2200, 1003, {}).response.status, 200);
        // Revoked token is unauthenticated, so while the peer is still throttled it receives 429; after expiry, 401.
        EXPECT_EQ(router.handle(authState, "192.168.1.60", 2300, 1004, {}).response.status, 429);
        EXPECT_EQ(router.handle(authState, "192.168.1.60", 8000, 1010, {}).response.status, 401);
    }
}

void testRemoteStateAndQr() {
    using namespace ot::remote;

    const QrMatrix qr = encodeQrCode("http://192.168.1.25:48484/#sec=testsecret");
    EXPECT(!qr.empty());
    EXPECT(qr.size >= 21);
    EXPECT_EQ(qr.modules.size(), static_cast<std::size_t>(qr.size) * static_cast<std::size_t>(qr.size));
    // Verify top-left 7x7 finder pattern border and center
    for (int i = 0; i < 7; ++i) {
        EXPECT(qr.at(i, 0));
        EXPECT(qr.at(i, 6));
        EXPECT(qr.at(0, i));
        EXPECT(qr.at(6, i));
    }
    EXPECT(qr.at(3, 3));
    EXPECT(!qr.at(1, 1));

    ot::catalog::Track tr;
    tr.id = "yt:abc123";
    tr.name = "Midnight Drive";
    tr.durationMs = 215000;
    tr.album.id = "alb1";
    tr.album.name = "Neon Nights";
    tr.album.images.push_back({"https://example.com/640.jpg", 640, 640});
    tr.artists.push_back({"art1", "Synthwave Duo"});

    NowPlaying np;
    np.track = &tr;
    np.status = "playing";
    np.playing = true;
    np.positionMs = 45000;
    np.durationMs = 215000;
    np.volume = 0.8f;
    np.liked = true;
    np.canLike = true;

    const json sj = json::parse(stateJson(np, nullptr), nullptr, false);
    EXPECT_EQ(sj["status"].get<std::string>(), std::string("playing"));
    EXPECT_EQ(sj["track"]["title"].get<std::string>(), std::string("Midnight Drive"));
    EXPECT_EQ(sj["track"]["cover"].get<std::string>(), std::string("https://example.com/640.jpg"));

    QueueView qv;
    qv.current = 0;
    qv.items.push_back({0, &tr});
    const json qj = json::parse(queueJson(qv, nullptr), nullptr, false);
    EXPECT_EQ(qj["current"].get<int>(), 0);
    EXPECT_EQ(qj["items"].size(), std::size_t{1});

    const json pj = json::parse(positionJson(46200, true, "Under streetlights"), nullptr, false);
    EXPECT_EQ(pj["p"].get<int64_t>(), 46200);
    EXPECT_EQ(pj["line"].get<std::string>(), std::string("Under streetlights"));
}

void testLiveLoopbackServerAndSse() {
    using namespace ot::remote;

    TempDir tmp(L"srv");
    DeviceStore store(tmp.path / L"remote.dat");
    store.load();

    Router::Config cfg;
    cfg.asset = [](std::wstring_view path) { return ot::core::resources::load(path); };
    cfg.strings = [] { return buildRemoteI18nJson(); };
    cfg.state = [] { return std::string("{\"v\":1,\"status\":\"playing\",\"playing\":true}"); };

    Router router(store, cfg);
    std::string observedCmd;
    router.onCall = [&](ApiCall call, Reply reply) {
        if (call.name == "cmd") observedCmd = call.body.value("cmd", std::string{});
        reply(Response::json(200, "{\"ok\":true}"));
    };

    Server server(router);
    int tickCount = 0;
    server.onTick = [&] {
        ++tickCount;
        server.broadcast("pos", positionJson(1000LL * tickCount, true, "Live lyric"));
    };

    Server::Options opt;
    opt.bindAddress = "127.0.0.1";
    opt.port = 48620;
    opt.portAttempts = 20;
    opt.tickMs = 100; // fast tick for loopback test
    std::string err;
    EXPECT(server.start(opt, &err));
    const uint16_t port = server.port();
    EXPECT(port != 0);
    server.broadcast("state", cfg.state());

    // Client 1: GET /theme.css then POST /api/pair over persistent keep-alive TCP socket
    SocketClient c1;
    EXPECT(c1.connectLoopback(port));
    std::string b1;
    const std::string hostHdr = "127.0.0.1:" + std::to_string(port);

    EXPECT(c1.sendAll("GET /theme.css HTTP/1.1\r\nHost: " + hostHdr + "\r\n\r\n"));
    const std::string cssResp = c1.recvHttpResponse(b1);
    EXPECT(cssResp.find("HTTP/1.1 200 OK") == 0);
    EXPECT(cssResp.find("--bg-raised:") != std::string::npos);

    const std::string pairBody = json({{"secret", store.pairingSecret()}}).dump();
    EXPECT(c1.sendAll("POST /api/pair HTTP/1.1\r\nHost: " + hostHdr + "\r\nUser-Agent: TestPhone (Pixel 9)\r\n" +
                      "Content-Type: application/json\r\nContent-Length: " + std::to_string(pairBody.size()) +
                      "\r\n\r\n" + pairBody));
    const std::string pairResp = c1.recvHttpResponse(b1);
    EXPECT(pairResp.find("HTTP/1.1 200 OK") == 0);
    const json pairJson = json::parse(pairResp.substr(pairResp.find("\r\n\r\n") + 4), nullptr, false);
    const std::string token = pairJson["token"].get<std::string>();
    const std::string devId = pairJson["device"]["id"].get<std::string>();
    EXPECT(!token.empty());
    EXPECT(!devId.empty());

    // Client 2: SSE /api/events stream
    SocketClient sse;
    EXPECT(sse.connectLoopback(port));
    EXPECT(sse.sendAll("GET /api/events HTTP/1.1\r\nHost: " + hostHdr + "\r\nAuthorization: Bearer " + token +
                       "\r\n\r\n"));
    std::string sseBuf;
    EXPECT(sse.recvUntil(sseBuf, "text/event-stream", 3000));
    EXPECT(sse.recvUntil(sseBuf, "event: state\n", 3000));
    EXPECT(sse.recvUntil(sseBuf, "event: pos\ndata: ", 3000));
    EXPECT(sseBuf.find("Live lyric") != std::string::npos);
    EXPECT_EQ(server.streamCount(), std::size_t{1});
    const auto streamDevs = server.streamDevices();
    EXPECT_EQ(streamDevs.size(), std::size_t{1});
    EXPECT_EQ(streamDevs[0], devId);

    // Client 1: async POST /api/cmd
    const std::string cmdBody = "{\"cmd\":\"toggle\"}";
    EXPECT(c1.sendAll("POST /api/cmd HTTP/1.1\r\nHost: " + hostHdr + "\r\nAuthorization: Bearer " + token +
                      "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(cmdBody.size()) +
                      "\r\n\r\n" + cmdBody));
    const std::string cmdResp = c1.recvHttpResponse(b1);
    EXPECT(cmdResp.find("HTTP/1.1 200 OK") == 0);
    EXPECT_EQ(observedCmd, std::string("toggle"));

    // Revoke & dropDevice disconnects active SSE socket cleanly
    store.revoke(devId);
    server.dropDevice(devId);
    EXPECT(sse.waitEof(3000));
    EXPECT_EQ(server.streamCount(), std::size_t{0});

    server.stop();
    EXPECT(!server.running());
}

} // namespace

int main() {
    testRemoteAuthAndDeviceStore();
    testRemoteHttpParserAndSerializer();
    testRemoteApiRouterAndEmbeddedAssets();
    testRemoteStateAndQr();
    testLiveLoopbackServerAndSse();
    return ottest::report("remote_test");
}
