#pragma once
// Cast protocol primitives matching v0.2.1 CastProtocol.cs: SSDP (DLNA MediaRenderer & Sonos ZonePlayer),
// UPnP XML device description & SOAP envelopes, DIDL-Lite metadata, mDNS _googlecast._tcp.local discovery,
// and CASTV2 length-prefixed protobuf wire framing.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::cast {

enum class CastKind : uint8_t { Cast, Dlna, Sonos };
enum class CastLook : uint8_t { Tv, Speaker, Group };

struct CastDevice {
    std::string id;
    std::string name;
    std::string address;
    std::string kind = "cast";   // "cast" | "dlna" | "sonos"
    CastLook look = CastLook::Tv;
    std::string ip;
    int port = 0;
    std::string model;
    std::string manufacturer;
    std::string location;
    std::string avTransportUrl;
    std::string renderingControlUrl;
    std::string connectionManagerUrl;

    std::string kindDisplay() const;
    friend bool operator==(const CastDevice&, const CastDevice&) = default;
};

struct SsdpReply {
    std::string location;
    std::string st;
    std::string usn;
};

struct SoapAnswer {
    bool ok = false;
    std::vector<std::pair<std::string, std::string>> values;
    std::string error;

    std::string get(std::string_view key) const;
};

struct CastWireMessage {
    std::string ns;
    std::string payload;
};

inline constexpr const char* kSsdpAddress = "239.255.255.250";
inline constexpr uint16_t kSsdpPort = 1900;
inline constexpr const char* kMdnsAddress = "224.0.0.251";
inline constexpr uint16_t kMdnsPort = 5353;
inline constexpr const char* kCastServiceName = "_googlecast._tcp.local";
inline constexpr const char* kMediaRendererTarget = "urn:schemas-upnp-org:device:MediaRenderer:1";
inline constexpr const char* kZonePlayerTarget = "urn:schemas-upnp-org:device:ZonePlayer:1";
inline constexpr const char* kAvTransportService = "urn:schemas-upnp-org:service:AVTransport:1";
inline constexpr const char* kRenderingControlService = "urn:schemas-upnp-org:service:RenderingControl:1";
inline constexpr const char* kConnectionManagerService = "urn:schemas-upnp-org:service:ConnectionManager:1";

std::string buildSsdpSearch(std::string_view searchTarget, int mxSeconds = 2);
std::optional<SsdpReply> parseSsdpReply(std::string_view datagram);
bool isApprovedSsdpLocation(std::string_view url, std::string_view senderIp);
bool isSameReceiverOrigin(std::string_view location, std::string_view url);
std::optional<CastDevice> parseUpnpDescription(std::string_view xmlText, std::string_view location);
std::string resolveUrl(std::string_view baseUrl, std::string_view reference);

std::string xmlEscape(std::string_view s);
std::string buildSoapEnvelope(std::string_view serviceType, std::string_view action,
                              const std::vector<std::pair<std::string, std::string>>& args);
std::string buildSetNextAvTransportEnvelope(std::string_view nextUri, std::string_view nextMetaData,
                                            std::string_view instanceId = "0");
SoapAnswer parseSoapAnswer(std::string_view xmlText);
std::string buildDidlLite(std::string_view title, std::string_view artist, std::string_view album,
                          std::string_view coverUrl, std::string_view mediaUrl, std::string_view mime,
                          int64_t durationMs, bool live = false);
std::string formatHms(int64_t ms);
int64_t parseHms(std::string_view text);

std::vector<uint8_t> buildMdnsPtrQuery(std::string_view serviceName = kCastServiceName);
std::vector<CastDevice> parseMdnsCastDevices(const uint8_t* packet, std::size_t size, std::string_view sourceIp);

std::vector<uint8_t> encodeCastMessage(std::string_view sourceId, std::string_view destinationId,
                                       std::string_view ns, std::string_view payloadUtf8);
std::optional<CastWireMessage> decodeCastMessage(const uint8_t* body, std::size_t size);

} // namespace ot::cast
