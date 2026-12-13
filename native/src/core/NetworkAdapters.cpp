#include "core/NetworkAdapters.h"

#include "core/Util.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <memory>

namespace ot::core {

namespace {

std::string asciiLower(std::string_view text) {
    std::string out(text);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool containsAnyVirtualMarker(std::string_view combinedLower) {
    static constexpr std::array<std::string_view, 24> kVirtualMarkers = {
        "virtual", "vmware", "virtualbox", "hyper-v", "vethernet", "wsl",      "docker",  "vpn",
        "tap-",    "tap adapter", "wireguard", "zerotier", "tailscale", "hamachi", "npcap", "loopback",
        "pseudo",  "teredo", "bluetooth",  "vbox",     "parallels", "openvpn", "fortinet", "sandbox"};
    return std::any_of(kVirtualMarkers.begin(), kVirtualMarkers.end(),
                       [&](std::string_view marker) { return combinedLower.find(marker) != std::string_view::npos; });
}

bool isRfc1918(uint32_t ipHostOrder) {
    const uint32_t b0 = (ipHostOrder >> 24) & 0xFFu;
    const uint32_t b1 = (ipHostOrder >> 16) & 0xFFu;
    return b0 == 10u || (b0 == 172u && b1 >= 16u && b1 <= 31u) || (b0 == 192u && b1 == 168u);
}

bool isCgnat(uint32_t ipHostOrder) {
    const uint32_t b0 = (ipHostOrder >> 24) & 0xFFu;
    const uint32_t b1 = (ipHostOrder >> 16) & 0xFFu;
    return b0 == 100u && b1 >= 64u && b1 <= 127u;
}

std::wstring adapterKindLabel(AdapterKind kind) {
    switch (kind) {
        case AdapterKind::Wifi: return L"Wi-Fi";
        case AdapterKind::Ethernet: return L"Ethernet";
        default: return L"Network";
    }
}

} // namespace

std::wstring LanAdapterInfo::displayLabel() const {
    std::wstring label = adapterKindLabel(kind) + L" \u2014 " + toWide(ip);
    if (!name.empty()) label += L" (" + toWide(name) + L")";
    if (isVirtual) label += L" [virtual]";
    return label;
}

int scoreLanAdapter(std::string_view name, std::string_view description, unsigned long ifType, bool hasGateway,
                    uint32_t ipv4HostOrder, AdapterKind* kindOut, bool* isVirtualOut) {
    const AdapterKind kind = ifType == IF_TYPE_IEEE80211       ? AdapterKind::Wifi
                             : ifType == IF_TYPE_ETHERNET_CSMACD ? AdapterKind::Ethernet
                                                                 : AdapterKind::Other;
    const std::string desc = asciiLower(std::string(name) + " " + std::string(description));
    const bool isVirt = containsAnyVirtualMarker(desc);
    if (kindOut) *kindOut = kind;
    if (isVirtualOut) *isVirtualOut = isVirt;

    int score = 0;
    if (kind == AdapterKind::Wifi) score += 30;
    else if (kind == AdapterKind::Ethernet) score += 25;
    if (hasGateway) score += 40;
    if (isRfc1918(ipv4HostOrder)) score += 10;
    if (isVirt) score -= 100;
    if (isCgnat(ipv4HostOrder)) score -= 20;
    return score;
}

std::vector<LanAdapterInfo> listLanAdapters() {
    std::vector<LanAdapterInfo> ranked;

    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer(size);
    DWORD rc = ::GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
    if (rc == ERROR_BUFFER_OVERFLOW && size > 0) {
        buffer.resize(size);
        rc = ::GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
    }
    if (rc != ERROR_SUCCESS) return ranked;

    for (const IP_ADAPTER_ADDRESSES* adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter;
         adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp) continue;
        if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK || adapter->IfType == IF_TYPE_TUNNEL) continue;

        bool hasGateway = false;
        for (const IP_ADAPTER_GATEWAY_ADDRESS_LH* gw = adapter->FirstGatewayAddress; gw; gw = gw->Next) {
            if (!gw->Address.lpSockaddr || gw->Address.lpSockaddr->sa_family != AF_INET) continue;
            const auto* sa = reinterpret_cast<const sockaddr_in*>(gw->Address.lpSockaddr);
            const uint32_t gwHost = ntohl(sa->sin_addr.S_un.S_addr);
            if (((gwHost >> 24) & 0xFFu) != 127u && gwHost != 0u) {
                hasGateway = true;
                break;
            }
        }

        const std::string friendlyName = adapter->FriendlyName ? toUtf8(adapter->FriendlyName) : std::string{};
        const std::string description = adapter->Description ? toUtf8(adapter->Description) : std::string{};

        for (const IP_ADAPTER_UNICAST_ADDRESS* ua = adapter->FirstUnicastAddress; ua; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
            const auto* sa = reinterpret_cast<const sockaddr_in*>(ua->Address.lpSockaddr);
            const uint32_t ipHost = ntohl(sa->sin_addr.S_un.S_addr);
            if (ipHost == 0u || ((ipHost >> 24) & 0xFFu) == 127u) continue;

            char ipStr[INET_ADDRSTRLEN]{};
            if (!::InetNtopA(AF_INET, &sa->sin_addr, ipStr, sizeof(ipStr))) continue;

            LanAdapterInfo info;
            info.ip = ipStr;
            info.name = friendlyName;
            info.description = description;
            info.score = scoreLanAdapter(friendlyName, description, adapter->IfType, hasGateway, ipHost, &info.kind,
                                         &info.isVirtual);
            ranked.push_back(std::move(info));
        }
    }

    std::stable_sort(ranked.begin(), ranked.end(), [](const LanAdapterInfo& a, const LanAdapterInfo& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.ip < b.ip;
    });
    return ranked;
}

std::string bestLanIpv4() {
    const auto adapters = listLanAdapters();
    return adapters.empty() ? std::string("127.0.0.1") : adapters.front().ip;
}

} // namespace ot::core
