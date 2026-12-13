#pragma once
// LAN Cast device discovery: SSDP (DLNA MediaRenderer & Sonos ZonePlayer) and mDNS (_googlecast._tcp.local)
// over active non-loopback IPv4 interfaces, plus LAN HTTP XML description fetch/SOAP transport helper.

#include "cast/CastProtocol.h"

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::cast {

// Performs a bounded LAN HTTP GET/POST to a discovered UPnP device endpoint (LAN IPv4/host allowed; SSRF public-only
// rules are intentionally relaxed here only for SSDP/explicit LAN renderers on port 1..65535).
struct LanHttpResponse {
    int status = 0;
    std::string body;
    std::string error;
    bool ok() const { return status >= 200 && status < 300; }
};

LanHttpResponse lanHttpRequest(std::string_view method, std::string_view url, std::string_view contentType = {},
                               std::string_view soapAction = {}, std::string_view body = {}, int timeoutMs = 4000);

using XmlFetchFn = std::function<std::optional<std::string>(std::string_view url)>;

class CastDiscoveryService {
public:
    std::vector<CastDevice> discover(int timeoutMs = 2400, const std::atomic<bool>* cancel = nullptr,
                                     const XmlFetchFn& xmlFetcher = {}) const;

    // Exposed helper for sorting/deduping discovered device lists deterministically.
    static std::vector<CastDevice> sortAndFilter(std::vector<CastDevice> devices);
};

} // namespace ot::cast
