#include "cast/CastProtocol.h"

#include "core/Util.h"

#include <windows.h>
#include <shlwapi.h>
#include <winhttp.h>
#include <xmllite.h>
#include <wrl/client.h>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace ot::cast {

using Microsoft::WRL::ComPtr;

namespace {

std::string lowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c));
    }
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        const char la = (ca >= 'A' && ca <= 'Z') ? static_cast<char>(ca - 'A' + 'a') : static_cast<char>(ca);
        const char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<char>(cb - 'A' + 'a') : static_cast<char>(cb);
        if (la != lb) return false;
    }
    return true;
}

bool icontains(std::string_view haystack, std::string_view needle) {
    return lowerAscii(haystack).find(lowerAscii(needle)) != std::string::npos;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

bool parseHostPort(std::string_view url, std::string& hostOut, int& portOut) {
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    const std::wstring wide = ot::core::toWide(url);
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &uc)) return false;
    hostOut = ot::core::toUtf8(host);
    portOut = uc.nPort > 0 ? static_cast<int>(uc.nPort) : 80;
    return !hostOut.empty();
}

// Only numeric private IPv4 addresses are accepted for SSDP. Avoid DNS and
// alternative address spellings that could resolve differently at connection time.
bool privateReceiverIp(std::string_view ip) {
    unsigned octets[4]{};
    for (int i = 0; i < 4; ++i) {
        const auto dot = ip.find('.');
        const auto part = ip.substr(0, dot);
        if (part.empty() || (part.size() > 1 && part.front() == '0')) return false;
        const auto result = std::from_chars(part.data(), part.data() + part.size(), octets[i]);
        if (result.ec != std::errc{} || result.ptr != part.data() + part.size() || octets[i] > 255) return false;
        if (i < 3 && dot == std::string_view::npos) return false;
        if (i == 3 && dot != std::string_view::npos) return false;
        if (dot != std::string_view::npos) ip.remove_prefix(dot + 1);
    }
    return octets[0] == 10 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
           (octets[0] == 192 && octets[1] == 168);
}

struct ReceiverOrigin {
    std::string host;
    INTERNET_SCHEME scheme{};
    INTERNET_PORT port{};
};

std::optional<ReceiverOrigin> receiverOrigin(std::string_view url) {
    if (url.empty() || url.find_first_of("\r\n\\") != std::string_view::npos ||
        url.find('\0') != std::string_view::npos) return std::nullopt;
    const std::wstring wide = ot::core::toWide(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{}, user[256]{}, password[256]{};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUserName = user; uc.dwUserNameLength = 255;
    uc.lpszPassword = password; uc.dwPasswordLength = 255;
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &uc) ||
        (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) ||
        uc.dwUserNameLength || uc.dwPasswordLength) return std::nullopt;
    std::string ip = ot::core::toUtf8(std::wstring_view(host, uc.dwHostNameLength));
    if (!privateReceiverIp(ip)) return std::nullopt;
    return ReceiverOrigin{std::move(ip), uc.nScheme, uc.nPort};
}

// Generic minimal XML node tree built from IXmlReader for UPnP descriptions and SOAP responses.
struct XmlNode {
    std::string name;
    std::string text;
    std::vector<XmlNode> children;

    const XmlNode* firstChild(std::string_view local) const {
        for (const auto& c : children) {
            if (c.name == local) return &c;
        }
        return nullptr;
    }

    std::string childText(std::string_view local) const {
        const auto* c = firstChild(local);
        return c ? std::string(trim(c->text)) : std::string{};
    }

    void collect(std::string_view local, std::vector<const XmlNode*>& out) const {
        std::vector<const XmlNode*> stack{this};
        while (!stack.empty()) {
            const XmlNode* cur = stack.back();
            stack.pop_back();
            if (cur->name == local) out.push_back(cur);
            for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) stack.push_back(&*it);
        }
    }

    const XmlNode* findFirstDescendant(std::string_view local) const {
        std::vector<const XmlNode*> stack{this};
        while (!stack.empty()) {
            const XmlNode* cur = stack.back();
            stack.pop_back();
            if (cur->name == local) return cur;
            for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) stack.push_back(&*it);
        }
        return nullptr;
    }

    const XmlNode* findFirstEndsWith(std::string_view suffix) const {
        std::vector<const XmlNode*> stack{this};
        while (!stack.empty()) {
            const XmlNode* cur = stack.back();
            stack.pop_back();
            if (cur->name.size() >= suffix.size() &&
                cur->name.compare(cur->name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                return cur;
            }
            for (auto it = cur->children.rbegin(); it != cur->children.rend(); ++it) stack.push_back(&*it);
        }
        return nullptr;
    }
};

std::optional<XmlNode> parseXmlTree(std::string_view xml) {
    if (xml.empty() || xml.size() > 2 * 1024 * 1024) return std::nullopt;
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()), static_cast<UINT>(xml.size())));
    if (!stream) return std::nullopt;
    ComPtr<IXmlReader> reader;
    if (FAILED(::CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr))) {
        return std::nullopt;
    }
    if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth, 64)) ||
        FAILED(reader->SetInput(stream.Get()))) {
        return std::nullopt;
    }

    XmlNode root;
    root.name = "#root";
    std::vector<std::size_t> path;
    constexpr std::size_t kMaxDepth = 64;
    constexpr std::size_t kMaxNodes = 4096;
    std::size_t nodeCount = 0;
    auto tip = [&]() -> XmlNode* {
        XmlNode* cur = &root;
        for (std::size_t idx : path) cur = &cur->children[idx];
        return cur;
    };
    XmlNodeType type = XmlNodeType_None;
    while (reader->Read(&type) == S_OK) {
        if (type == XmlNodeType_Element) {
            if (++nodeCount > kMaxNodes || path.size() >= kMaxDepth) return std::nullopt;
            const wchar_t* local = nullptr;
            UINT len = 0;
            if (SUCCEEDED(reader->GetLocalName(&local, &len)) && local) {
                XmlNode child;
                child.name = ot::core::toUtf8(std::wstring_view(local, len));
                const bool empty = reader->IsEmptyElement() != FALSE;
                XmlNode* parent = tip();
                parent->children.push_back(std::move(child));
                if (!empty) path.push_back(parent->children.size() - 1);
            }
        } else if (type == XmlNodeType_EndElement) {
            if (!path.empty()) path.pop_back();
        } else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA) {
            const wchar_t* val = nullptr;
            UINT len = 0;
            if (SUCCEEDED(reader->GetValue(&val, &len)) && val && !path.empty()) {
                tip()->text += ot::core::toUtf8(std::wstring_view(val, len));
            }
        }
    }
    if (root.children.empty()) return std::nullopt;
    return root;
}

std::string readDnsName(const uint8_t* buf, std::size_t size, int& p) {
    std::string out;
    int jumps = 0;
    int saveEnd = -1;
    int cur = p;
    while (cur >= 0 && static_cast<std::size_t>(cur) < size) {
        const uint8_t len = buf[cur];
        if (len == 0) {
            ++cur;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (static_cast<std::size_t>(cur + 1) >= size) return {};
            if (saveEnd < 0) saveEnd = cur + 2;
            cur = ((len & 0x3F) << 8) | buf[cur + 1];
            if (++jumps > 16) return {};
            continue;
        }
        ++cur;
        if (static_cast<std::size_t>(cur + len) > size) return {};
        if (!out.empty()) out.push_back('.');
        for (int i = 0; i < len; ++i) {
            unsigned char ch = buf[cur + i];
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch - 'A' + 'a');
            out.push_back(static_cast<char>(ch));
        }
        cur += len;
    }
    p = saveEnd >= 0 ? saveEnd : cur;
    return out;
}

void writeVarint(std::vector<uint8_t>& out, uint64_t v) {
    while (v >= 0x80ULL) {
        out.push_back(static_cast<uint8_t>((v & 0x7FULL) | 0x80ULL));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}

void writeFieldStr(std::vector<uint8_t>& out, int field, std::string_view val) {
    writeVarint(out, static_cast<uint64_t>((field << 3) | 2));
    writeVarint(out, static_cast<uint64_t>(val.size()));
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(val.data()),
               reinterpret_cast<const uint8_t*>(val.data()) + val.size());
}

uint64_t readVarint(const uint8_t* b, std::size_t size, std::size_t& idx) {
    uint64_t r = 0;
    int shift = 0;
    while (idx < size) {
        const uint8_t cur = b[idx++];
        if (shift < 64) r |= static_cast<uint64_t>(cur & 0x7FU) << shift;
        if ((cur & 0x80U) == 0) break;
        shift += 7;
    }
    return r;
}

} // namespace

std::string CastDevice::kindDisplay() const {
    if (kind == "cast") return "Chromecast";
    if (kind == "sonos") return "Sonos";
    return "DLNA";
}

std::string SoapAnswer::get(std::string_view key) const {
    for (const auto& [k, v] : values) {
        if (iequals(k, key)) return v;
    }
    return {};
}

std::string buildSsdpSearch(std::string_view searchTarget, int mxSeconds) {
    std::string out = "M-SEARCH * HTTP/1.1\r\nHOST: ";
    out += kSsdpAddress;
    out += ":";
    out += std::to_string(kSsdpPort);
    out += "\r\nMAN: \"ssdp:discover\"\r\nMX: ";
    out += std::to_string(mxSeconds);
    out += "\r\nST: ";
    out += searchTarget;
    out += "\r\n\r\n";
    return out;
}

std::optional<SsdpReply> parseSsdpReply(std::string_view datagram) {
    if (datagram.size() < 7 || !iequals(datagram.substr(0, 7), "HTTP/1.")) return std::nullopt;
    SsdpReply out;
    std::size_t pos = 0;
    while (pos < datagram.size()) {
        std::size_t end = datagram.find('\n', pos);
        std::string_view line = end == std::string_view::npos ? datagram.substr(pos) : datagram.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (const std::size_t c = line.find(':'); c != std::string_view::npos && c > 0) {
            const std::string_view k = trim(line.substr(0, c));
            const std::string_view v = trim(line.substr(c + 1));
            if (iequals(k, "LOCATION")) out.location = std::string(v);
            else if (iequals(k, "ST")) out.st = std::string(v);
            else if (iequals(k, "USN")) out.usn = std::string(v);
        }
        if (end == std::string_view::npos) break;
        pos = end + 1;
    }
    if (out.location.empty()) return std::nullopt;
    return out;
}

bool isApprovedSsdpLocation(std::string_view url, std::string_view senderIp) {
    const auto origin = receiverOrigin(url);
    return origin && privateReceiverIp(senderIp) && origin->host == senderIp;
}

bool isSameReceiverOrigin(std::string_view location, std::string_view url) {
    const auto a = receiverOrigin(location);
    const auto b = receiverOrigin(url);
    return a && b && a->host == b->host && a->scheme == b->scheme && a->port == b->port;
}

std::string resolveUrl(std::string_view baseUrl, std::string_view reference) {
    if (reference.rfind("http://", 0) == 0 || reference.rfind("https://", 0) == 0) return std::string(reference);
    const std::wstring wBase = ot::core::toWide(baseUrl);
    const std::wstring wRef = ot::core::toWide(reference);
    wchar_t combined[2048]{};
    DWORD size = 2048;
    if (SUCCEEDED(::UrlCombineW(wBase.c_str(), wRef.c_str(), combined, &size, 0))) {
        return ot::core::toUtf8(combined);
    }
    return std::string(reference);
}

std::optional<CastDevice> parseUpnpDescription(std::string_view xmlText, std::string_view location) {
    const auto tree = parseXmlTree(xmlText);
    if (!tree) return std::nullopt;

    std::string baseUrl;
    if (const auto* ub = tree->findFirstDescendant("URLBase")) baseUrl = std::string(trim(ub->text));
    if (baseUrl.empty()) baseUrl = std::string(location);
    if (!isSameReceiverOrigin(location, baseUrl)) return std::nullopt;

    std::vector<const XmlNode*> devices;
    tree->collect("device", devices);

    const XmlNode* target = nullptr;
    std::string avUrl, rcUrl, cmUrl;
    for (const auto* dev : devices) {
        std::string foundAv, foundRc, foundCm;
        for (const auto& child : dev->children) {
            if (child.name != "serviceList") continue;
            for (const auto& svc : child.children) {
                if (svc.name != "service") continue;
                const std::string svcType = svc.childText("serviceType");
                const std::string ctrlUrl = svc.childText("controlURL");
                if (ctrlUrl.empty()) continue;
                const std::string abs = resolveUrl(baseUrl, ctrlUrl);
                if (!isSameReceiverOrigin(location, abs)) return std::nullopt;
                if (icontains(svcType, "AVTransport")) foundAv = abs;
                else if (icontains(svcType, "RenderingControl")) foundRc = abs;
                else if (icontains(svcType, "ConnectionManager")) foundCm = abs;
            }
        }
        if (!foundAv.empty()) {
            target = dev;
            avUrl = std::move(foundAv);
            rcUrl = std::move(foundRc);
            cmUrl = std::move(foundCm);
            break;
        }
    }
    if (!target) return std::nullopt;

    std::string host;
    int port = 80;
    if (!parseHostPort(location, host, port)) return std::nullopt;

    const std::string name = target->childText("friendlyName");
    const std::string model = target->childText("modelName");
    const std::string mfg = target->childText("manufacturer");
    const std::string udn = lowerAscii(target->childText("UDN"));
    const bool isSonos = icontains(mfg, "Sonos") || icontains(model, "Sonos");

    CastDevice dev;
    dev.id = udn.empty() ? ("upnp:" + std::string(location)) : ("upnp:" + udn);
    dev.name = name.empty() ? ("Renderer (" + host + ")") : name;
    dev.address = std::string(location);
    dev.kind = isSonos ? "sonos" : "dlna";
    dev.look = isSonos ? CastLook::Speaker : CastLook::Tv;
    dev.ip = host;
    dev.port = port;
    dev.model = model;
    dev.manufacturer = mfg;
    dev.location = std::string(location);
    dev.avTransportUrl = std::move(avUrl);
    dev.renderingControlUrl = std::move(rcUrl);
    dev.connectionManagerUrl = std::move(cmUrl);
    return dev;
}

std::string xmlEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string buildSoapEnvelope(std::string_view serviceType, std::string_view action,
                              const std::vector<std::pair<std::string, std::string>>& args) {
    std::string sb = "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                     "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                     "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:";
    sb += action;
    sb += " xmlns:u=\"";
    sb += xmlEscape(serviceType);
    sb += "\">";
    for (const auto& [k, v] : args) {
        sb += '<';
        sb += k;
        sb += '>';
        sb += xmlEscape(v);
        sb += "</";
        sb += k;
        sb += '>';
    }
    sb += "</u:";
    sb += action;
    sb += "></s:Body></s:Envelope>";
    return sb;
}

std::string buildSetNextAvTransportEnvelope(std::string_view nextUri, std::string_view nextMetaData,
                                            std::string_view instanceId) {
    return buildSoapEnvelope(kAvTransportService, "SetNextAVTransportURI",
                             {{"InstanceID", std::string(instanceId)},
                              {"NextURI", std::string(nextUri)},
                              {"NextURIMetaData", std::string(nextMetaData)}});
}

SoapAnswer parseSoapAnswer(std::string_view xmlText) {
    const auto tree = parseXmlTree(xmlText);
    if (!tree) return {false, {}, "Malformed SOAP XML"};
    if (const auto* fault = tree->findFirstDescendant("Fault")) {
        std::string err;
        if (const auto* ed = fault->findFirstDescendant("errorDescription")) err = ed->text;
        else if (const auto* fs = fault->findFirstDescendant("faultstring")) err = fs->text;
        return {false, {}, err.empty() ? "UPnP Fault" : std::string(trim(err))};
    }
    SoapAnswer ans;
    ans.ok = true;
    if (const auto* resp = tree->findFirstEndsWith("Response")) {
        for (const auto& child : resp->children) {
            ans.values.emplace_back(child.name, child.text);
        }
    }
    return ans;
}

std::string buildDidlLite(std::string_view title, std::string_view artist, std::string_view album,
                          std::string_view coverUrl, std::string_view mediaUrl, std::string_view mime,
                          int64_t durationMs, bool live) {
    const char* cls = live ? "object.item.audioItem.audioBroadcast" : "object.item.audioItem.musicTrack";
    std::string pInfo = "http-get:*:";
    pInfo += mime;
    pInfo += ":DLNA.ORG_OP=";
    pInfo += live ? "00" : "01";
    pInfo += ";DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000";

    std::string sb = "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
                     "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
                     "xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
                     "<item id=\"0\" parentID=\"-1\" restricted=\"1\"><dc:title>";
    sb += xmlEscape(title);
    sb += "</dc:title>";
    if (!artist.empty()) {
        sb += "<upnp:artist>";
        sb += xmlEscape(artist);
        sb += "</upnp:artist>";
    }
    if (!album.empty()) {
        sb += "<upnp:album>";
        sb += xmlEscape(album);
        sb += "</upnp:album>";
    }
    if (!coverUrl.empty()) {
        sb += "<upnp:albumArtURI>";
        sb += xmlEscape(coverUrl);
        sb += "</upnp:albumArtURI>";
    }
    sb += "<upnp:class>";
    sb += cls;
    sb += "</upnp:class><res protocolInfo=\"";
    sb += xmlEscape(pInfo);
    sb += '"';
    if (!live && durationMs > 0) {
        sb += " duration=\"";
        sb += formatHms(durationMs);
        sb += '"';
    }
    sb += '>';
    sb += xmlEscape(mediaUrl);
    sb += "</res></item></DIDL-Lite>";
    return sb;
}

std::string formatHms(int64_t ms) {
    if (ms < 0) ms = 0;
    const int64_t totalSec = ms / 1000;
    const int64_t h = totalSec / 3600;
    const int64_t m = (totalSec / 60) % 60;
    const int64_t s = totalSec % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld:%02lld:%02lld", h, m, s);
    return buf;
}

int64_t parseHms(std::string_view text) {
    const std::string_view t = trim(text);
    if (t.empty() || iequals(t, "NOT_IMPLEMENTED")) return -1;
    const std::size_t c1 = t.find(':');
    const std::size_t c2 = c1 == std::string_view::npos ? std::string_view::npos : t.find(':', c1 + 1);
    if (c1 == std::string_view::npos || c2 == std::string_view::npos || t.find(':', c2 + 1) != std::string_view::npos)
        return -1;
    const std::string sh(t.substr(0, c1));
    const std::string sm(t.substr(c1 + 1, c2 - c1 - 1));
    const std::string ss(t.substr(c2 + 1));
    if (sh.empty() || sm.empty() || ss.empty()) return -1;
    char* end = nullptr;
    const long h = std::strtol(sh.c_str(), &end, 10);
    if (!end || *end != '\0' || h < 0 || h > 999999) return -1;
    const long m = std::strtol(sm.c_str(), &end, 10);
    if (!end || *end != '\0' || m < 0 || m >= 60) return -1;
    const double s = std::strtod(ss.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(s) || s < 0.0 || s >= 60.0) return -1;
    return static_cast<int64_t>((static_cast<double>(h) * 3600.0 + static_cast<double>(m) * 60.0 + s) * 1000.0);
}

std::vector<uint8_t> buildMdnsPtrQuery(std::string_view serviceName) {
    std::vector<uint8_t> out = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    std::size_t i = 0;
    while (i < serviceName.size()) {
        std::size_t dot = serviceName.find('.', i);
        if (dot == std::string_view::npos) dot = serviceName.size();
        const std::size_t len = dot - i;
        if (len > 0 && len < 64) {
            out.push_back(static_cast<uint8_t>(len));
            for (std::size_t j = i; j < dot; ++j) out.push_back(static_cast<uint8_t>(serviceName[j]));
        }
        i = dot + 1;
    }
    out.push_back(0);
    out.push_back(0);
    out.push_back(12);     // PTR
    out.push_back(0x80);   // QU bit
    out.push_back(1);      // IN
    return out;
}

std::vector<CastDevice> parseMdnsCastDevices(const uint8_t* packet, std::size_t size, std::string_view sourceIp) {
    std::vector<CastDevice> result;
    if (!packet || size < 12) return result;
    const uint16_t flags = static_cast<uint16_t>((packet[2] << 8) | packet[3]);
    if ((flags & 0x8000U) == 0) return result;

    const int qd = (packet[4] << 8) | packet[5];
    const int an = (packet[6] << 8) | packet[7];
    const int ns = (packet[8] << 8) | packet[9];
    const int ar = (packet[10] << 8) | packet[11];
    int pos = 12;

    for (int i = 0; i < qd; ++i) {
        (void)readDnsName(packet, size, pos);
        pos += 4;
        if (static_cast<std::size_t>(pos) > size) return result;
    }

    struct Srv {
        std::string host;
        int port = 8009;
    };
    std::vector<std::string> ptrInstances;
    std::unordered_map<std::string, Srv> srvMap;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> txtMap;
    std::unordered_map<std::string, std::string> aMap;

    const int total = an + ns + ar;
    for (int i = 0; i < total; ++i) {
        if (static_cast<std::size_t>(pos) >= size) break;
        const std::string owner = readDnsName(packet, size, pos);
        if (static_cast<std::size_t>(pos + 10) > size) break;
        const int type = (packet[pos] << 8) | packet[pos + 1];
        pos += 8;
        const int rdLen = (packet[pos] << 8) | packet[pos + 1];
        pos += 2;
        const int rdEnd = pos + rdLen;
        if (rdEnd < pos || static_cast<std::size_t>(rdEnd) > size) break;

        if (type == 12 && icontains(owner, "_googlecast._tcp")) {
            int p2 = pos;
            const std::string inst = readDnsName(packet, size, p2);
            if (!inst.empty() && std::find(ptrInstances.begin(), ptrInstances.end(), inst) == ptrInstances.end()) {
                ptrInstances.push_back(inst);
            }
        } else if (type == 33 && rdLen >= 6) {
            const int port = (packet[pos + 4] << 8) | packet[pos + 5];
            int p2 = pos + 6;
            srvMap[owner] = Srv{readDnsName(packet, size, p2), port};
        } else if (type == 16) {
            auto& kv = txtMap[owner];
            int p2 = pos;
            while (p2 < rdEnd) {
                const int slen = packet[p2++];
                if (slen <= 0 || p2 + slen > rdEnd) break;
                const std::string_view s(reinterpret_cast<const char*>(packet + p2), static_cast<std::size_t>(slen));
                p2 += slen;
                if (const std::size_t eq = s.find('='); eq != std::string_view::npos && eq > 0) {
                    kv[lowerAscii(s.substr(0, eq))] = std::string(s.substr(eq + 1));
                }
            }
        } else if (type == 1 && rdLen == 4) {
            aMap[owner] = std::to_string(packet[pos]) + "." + std::to_string(packet[pos + 1]) + "." +
                          std::to_string(packet[pos + 2]) + "." + std::to_string(packet[pos + 3]);
        }
        pos = rdEnd;
    }

    for (const auto& inst : ptrInstances) {
        const auto sit = srvMap.find(inst);
        if (sit == srvMap.end()) continue;
        const Srv& srv = sit->second;
        const auto tit = txtMap.find(inst);

        auto txtGet = [&](std::string_view k) -> std::string {
            if (tit == txtMap.end()) return {};
            const auto f = tit->second.find(std::string(k));
            return f == tit->second.end() ? std::string{} : f->second;
        };

        std::string id = txtGet("id");
        if (id.empty()) id = inst;
        std::string fn = txtGet("fn");
        if (fn.empty()) fn = inst.substr(0, inst.find('.'));
        std::string md = txtGet("md");
        if (md.empty()) md = "Chromecast";
        const std::string caStr = txtGet("ca");
        const int ca = caStr.empty() ? 0 : std::atoi(caStr.c_str());

        const auto ait = aMap.find(srv.host);
        const std::string ip = ait != aMap.end() ? ait->second : std::string(sourceIp);
        if (ip.empty()) continue;
        const int port = srv.port > 0 ? srv.port : 8009;
        const CastLook look = (port != 8009 && icontains(md, "Group"))
                                  ? CastLook::Group
                                  : ((ca & 1) == 0 ? CastLook::Speaker : CastLook::Tv);

        CastDevice dev;
        dev.id = "cast:" + id;
        dev.name = std::move(fn);
        dev.address = ip + ":" + std::to_string(port);
        dev.kind = "cast";
        dev.look = look;
        dev.ip = ip;
        dev.port = port;
        dev.model = std::move(md);
        dev.manufacturer = "Google";
        result.push_back(std::move(dev));
    }
    return result;
}

std::vector<uint8_t> encodeCastMessage(std::string_view sourceId, std::string_view destinationId,
                                       std::string_view ns, std::string_view payloadUtf8) {
    std::vector<uint8_t> body;
    body.reserve(sourceId.size() + destinationId.size() + ns.size() + payloadUtf8.size() + 32);
    writeVarint(body, (1ULL << 3) | 0);
    writeVarint(body, 0);
    writeFieldStr(body, 2, sourceId);
    writeFieldStr(body, 3, destinationId);
    writeFieldStr(body, 4, ns);
    writeVarint(body, (5ULL << 3) | 0);
    writeVarint(body, 0);
    writeFieldStr(body, 6, payloadUtf8);

    std::vector<uint8_t> framed(4 + body.size());
    const uint32_t len = static_cast<uint32_t>(body.size());
    framed[0] = static_cast<uint8_t>((len >> 24) & 0xFF);
    framed[1] = static_cast<uint8_t>((len >> 16) & 0xFF);
    framed[2] = static_cast<uint8_t>((len >> 8) & 0xFF);
    framed[3] = static_cast<uint8_t>(len & 0xFF);
    std::copy(body.begin(), body.end(), framed.begin() + 4);
    return framed;
}

std::optional<CastWireMessage> decodeCastMessage(const uint8_t* body, std::size_t size) {
    if (!body || size == 0) return std::nullopt;
    std::size_t p = 0;
    CastWireMessage out;
    while (p < size) {
        const uint64_t tag = readVarint(body, size, p);
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7ULL);
        if (wire == 0) {
            (void)readVarint(body, size, p);
        } else if (wire == 2) {
            const uint64_t len64 = readVarint(body, size, p);
            if (len64 > size - p) break;
            const std::size_t len = static_cast<std::size_t>(len64);
            if (field == 4) out.ns.assign(reinterpret_cast<const char*>(body + p), len);
            else if (field == 6) out.payload.assign(reinterpret_cast<const char*>(body + p), len);
            p += len;
        } else {
            break;
        }
    }
    if (out.ns.empty()) return std::nullopt;
    return out;
}

} // namespace ot::cast
