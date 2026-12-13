// Enumerates active IPv4 LAN interfaces for Phone Remote binding using the v0.2.1 PhoneRemoteServer scoring rules.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ot::core {

enum class AdapterKind : uint8_t { Wifi, Ethernet, Other };

struct LanAdapterInfo {
    std::string ip;
    std::string name;
    std::string description;
    AdapterKind kind = AdapterKind::Other;
    bool isVirtual = false;
    int score = 0;

    std::wstring displayLabel() const;
};

// Pure classifier/scorer (exposed for deterministic offline testing without machine NIC dependencies).
int scoreLanAdapter(std::string_view name, std::string_view description, unsigned long ifType, bool hasGateway,
                    uint32_t ipv4HostOrder, AdapterKind* kindOut = nullptr, bool* isVirtualOut = nullptr);

// Enumerates operational non-loopback/non-tunnel IPv4 interfaces ordered by preference (highest score first).
std::vector<LanAdapterInfo> listLanAdapters();
std::string bestLanIpv4();

} // namespace ot::core
