// Offline & 127.0.0.1 loopback tests for ot_cast: SSDP, UPnP XML & Sonos/DLNA SOAP, DIDL-Lite,
// mDNS _googlecast._tcp DNS-compressed packets, CASTV2 protobuf wire framing, HTTP 206 byte-range
// CastMediaServer, and CastingService UPnP lifecycle + WAV fallback trigger.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "TestHarness.h"
#include "cast/CastDiscovery.h"
#include "cast/CastMediaServer.h"
#include "cast/CastProtocol.h"
#include "cast/CastRenderer.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const wchar_t* tag) {
        wchar_t tmp[MAX_PATH]{};
        ::GetTempPathW(MAX_PATH, tmp);
        path = fs::path(tmp) / (std::wstring(L"ot-cast-test-") + tag + L"-" + std::to_wstring(::GetCurrentProcessId()));
        std::error_code ec;
        fs::remove_all(path, ec);
        ec.clear();
        fs::create_directories(path, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string httpGetSimple(uint16_t port, std::string_view reqText) {
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return {};
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = ::htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::closesocket(s);
        return {};
    }
    ::send(s, reqText.data(), static_cast<int>(reqText.size()), 0);
    std::string out;
    char buf[4096];
    for (;;) {
        const int n = ::recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        out.append(buf, static_cast<std::size_t>(n));
    }
    ::closesocket(s);
    return out;
}

void pushDnsLabel(std::vector<uint8_t>& pkt, std::string_view dotted) {
    std::size_t i = 0;
    while (i < dotted.size()) {
        std::size_t dot = dotted.find('.', i);
        if (dot == std::string_view::npos) dot = dotted.size();
        const std::size_t len = dot - i;
        pkt.push_back(static_cast<uint8_t>(len));
        for (std::size_t j = i; j < dot; ++j) pkt.push_back(static_cast<uint8_t>(dotted[j]));
        i = dot + 1;
    }
    pkt.push_back(0);
}

void pushU16(std::vector<uint8_t>& pkt, uint16_t v) {
    pkt.push_back(static_cast<uint8_t>(v >> 8));
    pkt.push_back(static_cast<uint8_t>(v & 0xFF));
}

void pushU32(std::vector<uint8_t>& pkt, uint32_t v) {
    pkt.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    pkt.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    pkt.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    pkt.push_back(static_cast<uint8_t>(v & 0xFF));
}

void testCastProtocolSsdpUpnpSoapAndDidl() {
    using namespace ot::cast;

    const std::string msearch = buildSsdpSearch(kMediaRendererTarget, 3);
    EXPECT(msearch.find("M-SEARCH * HTTP/1.1") == 0);
    EXPECT(msearch.find("MX: 3") != std::string::npos);

    const std::string reply =
        "HTTP/1.1 200 OK\r\n"
        "CACHE-CONTROL: max-age=1800\r\n"
        "location: http://192.168.1.50:1400/xml/device_description.xml\r\n"
        "ST: urn:schemas-upnp-org:device:ZonePlayer:1\r\n"
        "USN: uuid:RINCON_AAA::urn:schemas-upnp-org:device:ZonePlayer:1\r\n\r\n";
    EXPECT(isApprovedSsdpLocation("http://192.168.1.50:1400/xml", "192.168.1.50"));
    EXPECT(!isApprovedSsdpLocation("http://192.168.1.51/xml", "192.168.1.50"));
    EXPECT(!isApprovedSsdpLocation("http://127.0.0.1/xml", "127.0.0.1"));
    EXPECT(!isApprovedSsdpLocation("http://169.254.1.1/xml", "169.254.1.1"));
    EXPECT(!isSameReceiverOrigin("http://192.168.1.50:1400/", "http://192.168.1.50:80/control"));
    EXPECT(!isSameReceiverOrigin("http://192.168.1.50/", "http://192.168.1.51/control"));
    const std::string pin(64, 'a');
    EXPECT(matchesCastCertificatePin(pin, pin));
    EXPECT(!matchesCastCertificatePin(pin, std::string(64, 'b')));
    EXPECT(!matchesCastCertificatePin({}, {}));
    EXPECT(!matchesCastCertificatePin(std::string(64, 'z'), std::string(64, 'z')));
    EXPECT(!isValidCastStatusMessage(R"({"type":42})"));
    EXPECT(!isValidCastStatusMessage(R"({"type":"MEDIA_STATUS","status":[{"currentTime":"bad"}]})"));
    EXPECT(!isValidCastStatusMessage(R"({"type":"RECEIVER_STATUS","status":{"volume":{"level":1e100}}})"));
    EXPECT(isValidCastStatusMessage(R"({"type":"MEDIA_STATUS","status":[{"currentTime":2.5,"playerState":"PLAYING"}]})"));
    const auto ssdp = parseSsdpReply(reply);
    EXPECT(ssdp.has_value());
    EXPECT_EQ(ssdp->location, std::string("http://192.168.1.50:1400/xml/device_description.xml"));

    const std::string sonosXml =
        "<?xml version=\"1.0\"?>"
        "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">"
        "<device>"
        "<friendlyName>Living Room Sonos</friendlyName>"
        "<manufacturer>Sonos, Inc.</manufacturer>"
        "<modelName>Sonos Era 100</modelName>"
        "<UDN>uuid:RINCON_AAA</UDN>"
        "<serviceList>"
        "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>"
        "<controlURL>/MediaRenderer/AVTransport/Control</controlURL></service>"
        "<service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>"
        "<controlURL>/MediaRenderer/RenderingControl/Control</controlURL></service>"
        "</serviceList>"
        "</device></root>";
    const auto dev = parseUpnpDescription(sonosXml, ssdp->location);
    EXPECT(dev.has_value());
    EXPECT_EQ(dev->kind, std::string("sonos"));
    EXPECT(dev->look == CastLook::Speaker);
    EXPECT_EQ(dev->name, std::string("Living Room Sonos"));
    EXPECT_EQ(dev->avTransportUrl, std::string("http://192.168.1.50:1400/MediaRenderer/AVTransport/Control"));
    EXPECT_EQ(dev->renderingControlUrl, std::string("http://192.168.1.50:1400/MediaRenderer/RenderingControl/Control"));

    const std::string env = buildSoapEnvelope(kAvTransportService, "SetAVTransportURI",
                                              {{"InstanceID", "0"}, {"CurrentURI", "http://192.168.1.5/1.mp3?a=1&b=2"}});
    EXPECT(env.find("a=1&amp;b=2") != std::string::npos);

    const std::string okSoap =
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
        "<u:GetPositionInfoResponse xmlns:u=\"urn:schemas-upnp-org:service:AVTransport:1\">"
        "<RelTime>0:02:15</RelTime></u:GetPositionInfoResponse></s:Body></s:Envelope>";
    const auto ans = parseSoapAnswer(okSoap);
    EXPECT(ans.ok);
    EXPECT_EQ(ans.get("RelTime"), std::string("0:02:15"));
    EXPECT_EQ(parseHms("0:02:15"), int64_t{135'000});
    EXPECT_EQ(formatHms(3'723'000), std::string("1:02:03"));
    EXPECT_EQ(parseHms("NOT_IMPLEMENTED"), int64_t{-1});

    const std::string faultSoap =
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault>"
        "<detail><UPnPError><errorDescription>Illegal MIME-Type</errorDescription></UPnPError></detail>"
        "</s:Fault></s:Body></s:Envelope>";
    const auto fail = parseSoapAnswer(faultSoap);
    EXPECT(!fail.ok);
    EXPECT_EQ(fail.error, std::string("Illegal MIME-Type"));

    const std::string didl =
        buildDidlLite("Track &Roll", "Artist <1>", "Album", "", "http://192.168.1.5/a.mp3", "audio/mpeg", 180'000, false);
    EXPECT(didl.find("Track &amp;Roll") != std::string::npos);
    EXPECT(didl.find("duration=\"0:03:00\"") != std::string::npos);
}

void testCastProtocolMdnsAndCastv2Wire() {
    using namespace ot::cast;

    const auto q = buildMdnsPtrQuery();
    EXPECT(q.size() > 16);
    EXPECT(q[5] == 1);

    // Build valid synthetic mDNS response with PTR, SRV, TXT, A records
    std::vector<uint8_t> pkt = {0, 0, 0x84, 0x00, 0, 0, 0, 1, 0, 0, 0, 3};
    // Answer 1: PTR _googlecast._tcp.local -> cast-tv._googlecast._tcp.local
    const std::size_t ptrOwnerOff = pkt.size();
    pushDnsLabel(pkt, "_googlecast._tcp.local");
    pushU16(pkt, 12);
    pushU16(pkt, 1);
    pushU32(pkt, 120);
    std::vector<uint8_t> instWire;
    pushDnsLabel(instWire, "cast-tv");
    instWire.pop_back();
    instWire.push_back(0xC0);
    instWire.push_back(static_cast<uint8_t>(ptrOwnerOff));
    pushU16(pkt, static_cast<uint16_t>(instWire.size()));
    const std::size_t instOff = pkt.size();
    pkt.insert(pkt.end(), instWire.begin(), instWire.end());

    // Additional 1: SRV cast-tv._googlecast._tcp.local -> tv.local:8009
    pkt.push_back(0xC0);
    pkt.push_back(static_cast<uint8_t>(instOff));
    pushU16(pkt, 33);
    pushU16(pkt, 1);
    pushU32(pkt, 120);
    std::vector<uint8_t> srvWire;
    pushU16(srvWire, 0);
    pushU16(srvWire, 0);
    pushU16(srvWire, 8009);
    const std::size_t hostRelOff = srvWire.size();
    pushDnsLabel(srvWire, "tv.local");
    pushU16(pkt, static_cast<uint16_t>(srvWire.size()));
    const std::size_t hostAbsOff = pkt.size() + hostRelOff;
    pkt.insert(pkt.end(), srvWire.begin(), srvWire.end());

    // Additional 2: TXT
    pkt.push_back(0xC0);
    pkt.push_back(static_cast<uint8_t>(instOff));
    pushU16(pkt, 16);
    pushU16(pkt, 1);
    pushU32(pkt, 120);
    std::vector<uint8_t> txtWire;
    for (std::string_view kv : {"id=abc123", "fn=Studio Display", "md=Chromecast Ultra", "ca=5"}) {
        txtWire.push_back(static_cast<uint8_t>(kv.size()));
        txtWire.insert(txtWire.end(), kv.begin(), kv.end());
    }
    pushU16(pkt, static_cast<uint16_t>(txtWire.size()));
    pkt.insert(pkt.end(), txtWire.begin(), txtWire.end());

    // Additional 3: A tv.local -> 192.168.1.77
    pkt.push_back(0xC0);
    pkt.push_back(static_cast<uint8_t>(hostAbsOff));
    pushU16(pkt, 1);
    pushU16(pkt, 1);
    pushU32(pkt, 120);
    pushU16(pkt, 4);
    pkt.push_back(192);
    pkt.push_back(168);
    pkt.push_back(1);
    pkt.push_back(77);

    const auto parsed = parseMdnsCastDevices(pkt.data(), pkt.size(), "192.168.1.99");
    EXPECT_EQ(parsed.size(), std::size_t{1});
    if (!parsed.empty()) {
        EXPECT_EQ(parsed[0].id, std::string("cast:abc123"));
        EXPECT_EQ(parsed[0].name, std::string("Studio Display"));
        EXPECT_EQ(parsed[0].ip, std::string("192.168.1.77"));
        EXPECT_EQ(parsed[0].port, 8009);
        EXPECT(parsed[0].look == CastLook::Tv);
    }

    const auto wire = encodeCastMessage("sender-0", "receiver-0", "urn:x-cast:com.google.cast.receiver", "{\"type\":\"GET_STATUS\"}");
    EXPECT(wire.size() > 4);
    const uint32_t frameLen = (static_cast<uint32_t>(wire[0]) << 24) | (static_cast<uint32_t>(wire[1]) << 16) |
                              (static_cast<uint32_t>(wire[2]) << 8) | static_cast<uint32_t>(wire[3]);
    EXPECT_EQ(static_cast<std::size_t>(frameLen) + 4, wire.size());
    const auto dec = decodeCastMessage(wire.data() + 4, wire.size() - 4);
    EXPECT(dec.has_value());
    EXPECT_EQ(dec->ns, std::string("urn:x-cast:com.google.cast.receiver"));
    EXPECT_EQ(dec->payload, std::string("{\"type\":\"GET_STATUS\"}"));
}

void testCastMediaServerRangeAndHeadLoopback() {
    using namespace ot::cast;

    TempDir tmp(L"media");
    const fs::path audioFile = tmp.path / L"sample.mp3";
    const std::string payload = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    {
        std::ofstream out(audioFile, std::ios::binary | std::ios::trunc);
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }

    CastMediaServer server;
    EXPECT(server.start("127.0.0.1", 49150));
    const uint16_t port = server.port();
    EXPECT(port != 0);

    const std::string url = server.publishFile(audioFile, "audio/mpeg", ".mp3");
    const std::size_t slash3 = url.find('/', url.find("://") + 3);
    const std::string pathPart = url.substr(slash3);
    const auto tokenEnd = pathPart.find('/', 1);
    EXPECT(tokenEnd == 33);
    EXPECT(pathPart.substr(1, 32).find_first_not_of("0123456789abcdef") == std::string::npos);

    const std::string r404 = httpGetSimple(port, "GET /badtoken/1.mp3 HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(r404.find("404 Not Found") != std::string::npos);

    const std::string headResp = httpGetSimple(port, "HEAD " + pathPart + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(headResp.find("200 OK") != std::string::npos);
    EXPECT(headResp.find("Accept-Ranges: bytes") != std::string::npos);
    EXPECT(headResp.find("transferMode.dlna.org: Streaming") != std::string::npos);
    EXPECT(headResp.find("012345") == std::string::npos);

    const std::string rangeResp =
        httpGetSimple(port, "GET " + pathPart + " HTTP/1.1\r\nHost: 127.0.0.1\r\nRange: bytes=10-15\r\n\r\n");
    EXPECT(rangeResp.find("206 Partial Content") != std::string::npos);
    EXPECT(rangeResp.find("Content-Range: bytes 10-15/36") != std::string::npos);
    const std::size_t bodyPos = rangeResp.find("\r\n\r\n");
    EXPECT(bodyPos != std::string::npos);
    EXPECT_EQ(rangeResp.substr(bodyPos + 4), std::string("ABCDEF"));

    // Publishing the next track must keep the currently playing URL alive (bounded 4-item window).
    const auto nextUrl = server.publishFile(audioFile, "audio/mpeg", ".mp3");
    EXPECT(!nextUrl.empty() && nextUrl != url);
    const auto stillAlive = httpGetSimple(port, "HEAD " + pathPart + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(stillAlive.find("200 OK") != std::string::npos);

    // Publishing 3 more items evicts the oldest (original) URL past kMaxPublishedItems (4).
    std::string latestUrl;
    for (int k = 0; k < 3; ++k) latestUrl = server.publishFile(audioFile, "audio/mpeg", ".mp3");
    const auto evicted = httpGetSimple(port, "HEAD " + pathPart + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(evicted.find("404 Not Found") != std::string::npos);

    const std::size_t latestScheme = latestUrl.find("://");
    const std::size_t latestSlash = latestUrl.find('/', latestScheme + 3);
    const std::string latestPath = latestUrl.substr(latestSlash);
    const auto latestAlive = httpGetSimple(port, "HEAD " + latestPath + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(latestAlive.find("200 OK") != std::string::npos);
    server.retireItems();
    const auto retired = httpGetSimple(port, "HEAD " + latestPath + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    EXPECT(retired.find("404 Not Found") != std::string::npos);

    server.stop();
    EXPECT(!server.running());
}

void testUpnpCastingServiceAndWavFallback() {
    using namespace ot::cast;

    TempDir tmp(L"upnp");
    const fs::path localTrack = tmp.path / L"dummy.flac";
    {
        std::ofstream out(localTrack, std::ios::binary | std::ios::trunc);
        out << "NOT_A_REAL_FLAC_JUST_FOR_URI";
    }

    CastDevice dlna;
    dlna.id = "upnp:uuid:living-room";
    dlna.name = "Living Room DLNA";
    dlna.kind = "dlna";
    dlna.ip = "127.0.0.1";
    dlna.avTransportUrl = "http://127.0.0.1:49999/AVTransport";
    dlna.renderingControlUrl = "http://127.0.0.1:49999/RenderingControl";

    std::vector<std::string> actions;
    CastingService svc(tmp.path);
    svc.setSoapTransportForTests([&](std::string_view, std::string_view, std::string_view action,
                                     const std::vector<std::pair<std::string, std::string>>& args) -> SoapAnswer {
        actions.emplace_back(action);
        if (action == "GetVolume") return {true, {{"CurrentVolume", "45"}}, {}};
        if (action == "GetTransportInfo") return {true, {{"CurrentTransportState", "PLAYING"}}, {}};
        if (action == "GetPositionInfo") return {true, {{"RelTime", "0:00:42"}}, {}};
        if (action == "SetAVTransportURI") {
            // Confirm published HTTP media URL is genuinely reachable over loopback WinSock during load!
            for (const auto& [k, v] : args) {
                if (k == "CurrentURI") {
                    const std::size_t pos = v.find('/', v.find("://") + 3);
                    const std::string p = v.substr(pos);
                    const std::string getRes =
                        httpGetSimple(svc.mediaServer().port(), "HEAD " + p + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
                    EXPECT(getRes.find("200 OK") != std::string::npos);
                }
            }
        }
        return {true, {}, {}};
    });

    CastTrack track;
    track.id = "t1";
    track.title = "Night Drive";
    track.artist = "Artist";
    track.localPath = localTrack;
    track.durationMs = 120'000;

    EXPECT(svc.connect(dlna, &track, 5000, true));
    EXPECT(svc.isConnected());
    EXPECT_EQ(svc.status().volumePercent, 45);
    EXPECT(svc.status().state == CastPlayState::Playing);
    EXPECT(svc.togglePause());
    EXPECT(svc.status().state == CastPlayState::Paused);
    EXPECT(svc.seek(35'000));
    EXPECT_EQ(svc.status().positionMs, int64_t{35'000});
    EXPECT(svc.setVolume(80));
    EXPECT_EQ(svc.status().volumePercent, 80);
    svc.disconnect(true);
    EXPECT(!svc.isConnected());

    bool sawSetUri = false, sawPlay = false, sawPause = false, sawSeek = false, sawSetVol = false, sawStop = false;
    for (const auto& a : actions) {
        if (a == "SetAVTransportURI") sawSetUri = true;
        else if (a == "Play") sawPlay = true;
        else if (a == "Pause") sawPause = true;
        else if (a == "Seek") sawSeek = true;
        else if (a == "SetVolume") sawSetVol = true;
        else if (a == "Stop") sawStop = true;
    }
    EXPECT(sawSetUri && sawPlay && sawPause && sawSeek && sawSetVol && sawStop);
}

} // namespace

int main() {
    testCastProtocolSsdpUpnpSoapAndDidl();
    testCastProtocolMdnsAndCastv2Wire();
    testCastMediaServerRangeAndHeadLoopback();
    testUpnpCastingServiceAndWavFallback();
    return ottest::report("cast_test");
}
