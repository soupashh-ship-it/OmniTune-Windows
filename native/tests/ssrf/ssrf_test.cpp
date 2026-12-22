// Mirrors v0.2.1 Network_SsrfHostGuardRejectsLoopbackAndPrivateIps and verifies proxy credentials + local mock HTTP proxy.
#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Secret.h"
#include "core/Settings.h"
#include "core/Socks5Bridge.h"
#include "TestHarness.h"
#include "core/DownloadLimit.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>

using ot::core::AppPaths;
using ot::core::HttpClient;
using ot::core::PublicHostGuard;
using ot::core::Secret;
using ot::core::Settings;
namespace fs = std::filesystem;

namespace {
uint32_t hostOrder(const char* literal) {
    IN_ADDR address{};
    ::InetPtonA(AF_INET, literal, &address);
    return ntohl(address.S_un.S_addr);
}

fs::path createIsolatedTestDir() {
    wchar_t tempBuf[MAX_PATH]{};
    ::GetTempPathW(MAX_PATH, tempBuf);
    fs::path root = fs::path(tempBuf) / (L"omnitune-ssrf-test-" + std::to_wstring(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    ::SetEnvironmentVariableW(L"OMNITUNE_DATA_DIR", root.wstring().c_str());
    return root;
}

void removeIsolatedTestDir(const fs::path& root) {
    if (root.empty()) return;
    std::error_code ec;
    const auto status = fs::symlink_status(root, ec);
    if (ec || !fs::exists(status) || fs::is_symlink(status)) return;
    fs::remove_all(root, ec);
}

struct MockProxyOutcome {
    std::atomic<int> connections{0};
    std::atomic<bool> sawTargetRequest{false};
    std::atomic<bool> sawBasicAuth{false};
};

void sendString(SOCKET client, std::string_view data) {
    size_t sentTotal = 0;
    while (sentTotal < data.size()) {
        const int sent = ::send(client, data.data() + sentTotal, static_cast<int>(data.size() - sentTotal), 0);
        if (sent <= 0) break;
        sentTotal += static_cast<size_t>(sent);
    }
}

std::string readHttpHeaders(SOCKET client) {
    std::string req;
    char buf[2048];
    for (int i = 0; i < 32; ++i) {
        const int n = ::recv(client, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (req.find("\r\n\r\n") != std::string::npos) break;
    }
    return req;
}

void testMockHttpProxyWithAuth() {
    SOCKET listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    EXPECT(listener != INVALID_SOCKET);
    if (listener == INVALID_SOCKET) return;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    EXPECT(::bind(listener, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);
    EXPECT(::listen(listener, 4) == 0);

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    EXPECT(::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0);
    const int proxyPort = ntohs(bound.sin_port);
    EXPECT(proxyPort > 0);

    MockProxyOutcome outcome;
    std::atomic<bool> stop{false};
    std::thread server([&] {
        while (!stop.load()) {
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(listener, &rd);
            timeval tv{0, 50'000};
            if (::select(0, &rd, nullptr, nullptr, &tv) <= 0) continue;
            SOCKET client = ::accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) continue;
            outcome.connections.fetch_add(1);
            const std::string request = readHttpHeaders(client);
            if (request.find("GET http://1.1.1.1/proxy-check ") == 0) outcome.sawTargetRequest.store(true);
            // Base64("ot-user:ot-pass") == "b3QtdXNlcjpvdC1wYXNz"
            if (request.find("Proxy-Authorization: Basic b3QtdXNlcjpvdC1wYXNz") != std::string::npos) {
                outcome.sawBasicAuth.store(true);
                sendString(client,
                           "HTTP/1.1 200 OK\r\n"
                           "Content-Type: text/plain\r\n"
                           "Content-Length: 14\r\n"
                           "Connection: close\r\n\r\n"
                           "via-mock-proxy");
            } else {
                sendString(client,
                           "HTTP/1.1 407 Proxy Authentication Required\r\n"
                           "Proxy-Authenticate: Basic realm=\"omnitune\"\r\n"
                           "Content-Length: 0\r\n"
                           "Connection: close\r\n\r\n");
            }
            ::closesocket(client);
        }
    });

    auto& settings = Settings::get();
    const auto& paths = AppPaths::get();

    settings.set("proxyMode", "off");
    HttpClient::get().rebuild();
    EXPECT_EQ(HttpClient::get().proxyDescription(), std::string("off"));

    settings.set("proxyMode", "http");
    settings.set("proxyHost", "127.0.0.1");
    settings.set("proxyPort", 0);
    HttpClient::get().rebuild();
    EXPECT_EQ(HttpClient::get().proxyDescription(), std::string("system"));

    settings.set("proxyPort", proxyPort);
    settings.set("proxyUser", "ot-user");
    settings.set("proxyBypassLocal", true);
    EXPECT(Secret::write(paths.proxySecrets, "ot-pass"));
    const auto storedSecret = Secret::read(paths.proxySecrets);
    EXPECT(storedSecret.has_value() && *storedSecret == "ot-pass");
    HttpClient::get().rebuild();
    EXPECT_EQ(HttpClient::get().proxyDescription(), std::string("http://127.0.0.1:") + std::to_string(proxyPort));

    const auto response = HttpClient::get().get("http://1.1.1.1/proxy-check");
    EXPECT(response.error.empty());
    EXPECT_EQ(response.status, 200);
    EXPECT_EQ(response.body, std::string("via-mock-proxy"));
    EXPECT(outcome.sawTargetRequest.load());
    EXPECT(outcome.sawBasicAuth.load());
    EXPECT(outcome.connections.load() >= 2);

    // PublicHostGuard must still block loopback/local targets when a custom proxy and bypassLocal are active.
    const auto blockedLocal = HttpClient::get().get("http://127.0.0.1:" + std::to_string(proxyPort) + "/blocked");
    EXPECT(!blockedLocal.ok());
    EXPECT(blockedLocal.error.find("PublicHostGuard") != std::string::npos);
    const auto blockedLocalhost = HttpClient::get().get("http://localhost/blocked");
    EXPECT(!blockedLocalhost.ok());
    EXPECT(blockedLocalhost.error.find("PublicHostGuard") != std::string::npos);

    settings.set("proxyMode", "socks5");
    HttpClient::get().rebuild();
    EXPECT_EQ(HttpClient::get().proxyDescription(), std::string("socks5://127.0.0.1:") + std::to_string(proxyPort));
    settings.set("proxyMode", "off");
    HttpClient::get().rebuild();

    EXPECT(Secret::remove(paths.proxySecrets));
    EXPECT(!Secret::read(paths.proxySecrets).has_value());

    stop.store(true);
    ::closesocket(listener);
    server.join();
}
} // namespace

int main() {
    constexpr auto cap = ot::core::detail::kMaxDownloadBytes;
    EXPECT(ot::core::detail::fitsDownload(cap - 1, 1));
    EXPECT(!ot::core::detail::fitsDownload(cap, 1));
    EXPECT(!ot::core::detail::fitsDownload(-1, 1));

    const fs::path isolatedDir = createIsolatedTestDir();
    WSADATA data{};
    ::WSAStartup(MAKEWORD(2, 2), &data);

    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("127.0.0.1")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("10.0.0.1")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("192.168.1.5")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("172.16.0.1")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("169.254.1.1")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("100.64.0.1")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("192.0.0.4")));
    EXPECT(PublicHostGuard::isPrivateOrReservedIp(hostOrder("198.18.0.1")));
    EXPECT(!PublicHostGuard::isPrivateOrReservedIp(hostOrder("8.8.8.8")));
    EXPECT(!PublicHostGuard::isPrivateOrReservedIp(hostOrder("1.1.1.1")));

    // localhost by name, a private URL and a non-HTTP scheme must all be refused.
    EXPECT(!PublicHostGuard::validateUrl("http://localhost/stream.mp3").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://192.168.1.5/stream.mp3").allowed);
    EXPECT(!PublicHostGuard::validateUrl("file:///C:/Windows/win.ini").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://127.0.0.1:48484/api/state").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://host.local/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://media.internal/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://user:password@8.8.8.8/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[::ffff:127.0.0.1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[2001:db8::1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[100::1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[64:ff9b::8.8.8.8]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[64:ff9b:1::1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[2002:0808:0808::1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[2001::1]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("http://[::0102:0304]/stream").allowed);
    EXPECT(!PublicHostGuard::validateUrl("not a url").allowed);

    // Socks5Bridge authority parsing & per-session loopback Proxy-Authorization enforcement.
    {
        using ot::core::Socks5Bridge;
        std::string host;
        int port = 0;
        EXPECT(Socks5Bridge::isValidAuthority("[::1]:8080", host, port, 443) && host == "::1" && port == 8080);
        EXPECT(Socks5Bridge::isValidAuthority("[::1]", host, port, 443) && host == "::1" && port == 443);
        EXPECT(!Socks5Bridge::isValidAuthority("[::1]junk", host, port, 443));
        EXPECT(!Socks5Bridge::isValidAuthority("user@example.com:443", host, port, 443));
        EXPECT(!Socks5Bridge::isValidAuthority("example.com:0", host, port, 443));
        EXPECT(!Socks5Bridge::isValidAuthority("example.com:70000", host, port, 443));
        EXPECT(!Socks5Bridge::isValidAuthority("a:b:c", host, port, 443));
        EXPECT(!Socks5Bridge::isValidAuthority("example.com\r\n:443", host, port, 443));

        const std::string ep = Socks5Bridge::get().ensureEndpoint("127.0.0.1", 9, "", "");
        const std::string tok = Socks5Bridge::get().proxyAuthToken();
        EXPECT(!ep.empty() && tok.size() >= 32);
        const size_t colon = ep.rfind(':');
        if (colon != std::string::npos) {
            const int lp = std::stoi(ep.substr(colon + 1));
            auto rawReq = [&](const std::string& req) {
                SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                if (s == INVALID_SOCKET) return std::string{};
                sockaddr_in addr{};
                addr.sin_family = AF_INET;
                addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                addr.sin_port = htons(static_cast<u_short>(lp));
                std::string resp;
                if (::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
                    sendString(s, req);
                    resp = readHttpHeaders(s);
                }
                ::closesocket(s);
                return resp;
            };
            const std::string noAuth = rawReq("CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n\r\n");
            EXPECT(noAuth.find("HTTP/1.1 407 ") == 0);
            const std::string badAuth = rawReq(
                "CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n"
                "Proxy-Authorization: Bearer wrongtoken\r\n\r\n");
            EXPECT(badAuth.find("HTTP/1.1 407 ") == 0);
            const std::string goodAuth = rawReq(
                "CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n"
                "Proxy-Authorization: Bearer " + tok + "\r\n\r\n");
            EXPECT(goodAuth.find("HTTP/1.1 502 ") == 0);
        }
        Socks5Bridge::get().stop();
        EXPECT(Socks5Bridge::get().proxyAuthToken().empty());
    }

    EXPECT_EQ(HttpClient::proxyBypassList(true), std::wstring(L"<local>"));
    EXPECT(HttpClient::proxyBypassList(false).empty());

    // Caller headers override matching default headers case-insensitively without duplicates.
    constexpr std::pair<std::string_view, std::string_view> kHeaderDefaults[] = {
        {"User-Agent", "DefaultAgent/1.0"},
        {"Accept-Language", "en-US"},
    };
    const std::wstring mergedHeaders = HttpClient::buildRequestHeaders(
        kHeaderDefaults, {{"user-agent", "CustomAgent/2.0"}, {"Accept", "application/json"}});
    EXPECT(mergedHeaders.find(L"DefaultAgent/1.0") == std::wstring::npos);
    EXPECT(mergedHeaders.find(L"User-Agent: CustomAgent/2.0\r\n") != std::wstring::npos);
    EXPECT(mergedHeaders.find(L"Accept-Language: en-US\r\n") != std::wstring::npos);
    EXPECT(mergedHeaders.find(L"Accept: application/json\r\n") != std::wstring::npos);

    // A public literal address needs no DNS and must pass (case-insensitive scheme).
    const auto publicIp = PublicHostGuard::validateUrl("https://1.1.1.1/");
    EXPECT(publicIp.allowed);
    EXPECT(PublicHostGuard::validateUrl("HTTPS://1.1.1.1/").allowed);
    const auto blockedUpperLoopback = HttpClient::get().get("HTTPS://127.0.0.1/blocked");
    EXPECT(!blockedUpperLoopback.ok());
    EXPECT(blockedUpperLoopback.error.find("PublicHostGuard") != std::string::npos);

    testMockHttpProxyWithAuth();

    ::WSACleanup();
    removeIsolatedTestDir(isolatedDir);
    return ottest::report("ssrf_test");
}
