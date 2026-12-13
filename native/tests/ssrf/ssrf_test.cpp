// Mirrors v0.2.1 Network_SsrfHostGuardRejectsLoopbackAndPrivateIps.
#include "core/Http.h"
#include "TestHarness.h"

#include <winsock2.h>
#include <ws2tcpip.h>

using ot::core::PublicHostGuard;

namespace {
uint32_t hostOrder(const char* literal) {
    IN_ADDR address{};
    ::InetPtonA(AF_INET, literal, &address);
    return ntohl(address.S_un.S_addr);
}
} // namespace

int main() {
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
    EXPECT(!PublicHostGuard::validateUrl("not a url").allowed);

    EXPECT_EQ(ot::core::HttpClient::proxyBypassList(true), std::wstring(L"<local>"));
    EXPECT(ot::core::HttpClient::proxyBypassList(false).empty());

    // A public literal address needs no DNS and must pass.
    const auto publicIp = PublicHostGuard::validateUrl("https://1.1.1.1/");
    EXPECT(publicIp.allowed);

    ::WSACleanup();
    return ottest::report("ssrf_test");
}
