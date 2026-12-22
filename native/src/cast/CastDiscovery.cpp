#include <winsock2.h>
#include <ws2tcpip.h>

#include "cast/CastDiscovery.h"

#include "core/NetworkAdapters.h"
#include "core/Util.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace ot::cast {

namespace {

int kindRank(std::string_view kind) {
    if (kind == "cast") return 0;
    if (kind == "sonos") return 1;
    return 2;
}

std::string lowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c));
    }
    return out;
}

} // namespace

LanHttpResponse lanHttpRequest(std::string_view method, std::string_view url, std::string_view contentType,
                               std::string_view soapAction, std::string_view body, int timeoutMs) {
    LanHttpResponse out;
    const std::wstring wUrl = ot::core::toWide(url);
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    wchar_t extra[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2047;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2047;
    if (!::WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
        out.error = "Invalid LAN URL";
        return out;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTP && uc.nScheme != INTERNET_SCHEME_HTTPS) {
        out.error = "Unsupported URL scheme";
        return out;
    }
    if (contentType.find_first_of("\r\n\"\0", 0, 4) != std::string_view::npos ||
        soapAction.find_first_of("\r\n\"\0", 0, 4) != std::string_view::npos) {
        out.error = "Invalid header characters";
        return out;
    }

    HINTERNET hSession = ::WinHttpOpen(L"OmniTune-Cast/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
    if (!hSession) {
        out.error = "WinHttpOpen failed";
        return out;
    }
    ::WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    HINTERNET hConn = ::WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConn) {
        out.error = "WinHttpConnect failed";
        ::WinHttpCloseHandle(hSession);
        return out;
    }

    const std::wstring wMethod = ot::core::toWide(method);
    std::wstring targetPath = path[0] ? std::wstring(path) : std::wstring(L"/");
    if (extra[0]) targetPath.append(extra);
    const DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = ::WinHttpOpenRequest(hConn, wMethod.c_str(), targetPath.c_str(), nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) {
        out.error = "WinHttpOpenRequest failed";
        ::WinHttpCloseHandle(hConn);
        ::WinHttpCloseHandle(hSession);
        return out;
    }

    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!::WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) {
        out.error = "Cannot disable LAN HTTP redirects";
        ::WinHttpCloseHandle(hReq);
        ::WinHttpCloseHandle(hConn);
        ::WinHttpCloseHandle(hSession);
        return out;
    }

    std::wstring hdrs;
    if (!contentType.empty()) hdrs += L"Content-Type: " + ot::core::toWide(contentType) + L"\r\n";
    if (!soapAction.empty()) hdrs += L"SOAPACTION: \"" + ot::core::toWide(soapAction) + L"\"\r\n";
    if (!hdrs.empty()) {
        ::WinHttpAddRequestHeaders(hReq, hdrs.c_str(), static_cast<DWORD>(hdrs.size()), WINHTTP_ADDREQ_FLAG_ADD);
    }

    LPVOID optBody = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    const DWORD bodyLen = static_cast<DWORD>(body.size());
    if (::WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, optBody, bodyLen, bodyLen, 0) &&
        ::WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        ::WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status,
                              &statusSize, nullptr);
        out.status = static_cast<int>(status);

        DWORD avail = 0;
        while (::WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
            if (out.body.size() + avail > 2 * 1024 * 1024) break;
            const std::size_t old = out.body.size();
            out.body.resize(old + avail);
            DWORD read = 0;
            if (!::WinHttpReadData(hReq, out.body.data() + old, avail, &read)) break;
            out.body.resize(old + read);
        }
    } else {
        out.error = "WinHttp request failed";
    }

    ::WinHttpCloseHandle(hReq);
    ::WinHttpCloseHandle(hConn);
    ::WinHttpCloseHandle(hSession);
    return out;
}

std::vector<CastDevice> CastDiscoveryService::sortAndFilter(std::vector<CastDevice> devices) {
    std::unordered_map<std::string, CastDevice> byId;
    for (auto& d : devices) {
        if (d.id.empty()) continue;
        byId.try_emplace(lowerAscii(d.id), std::move(d));
    }
    std::vector<CastDevice> out;
    out.reserve(byId.size());
    for (auto& [_, d] : byId) out.push_back(std::move(d));
    std::sort(out.begin(), out.end(), [](const CastDevice& a, const CastDevice& b) {
        const int ra = kindRank(a.kind);
        const int rb = kindRank(b.kind);
        if (ra != rb) return ra < rb;
        const std::string na = lowerAscii(a.name);
        const std::string nb = lowerAscii(b.name);
        if (na != nb) return na < nb;
        return a.id < b.id;
    });
    return out;
}

std::vector<CastDevice> CastDiscoveryService::discover(int timeoutMs, const std::atomic<bool>* cancel,
                                                       const XmlFetchFn& xmlFetcher) const {
    WSADATA wsa{};
    const bool wsaOk = ::WSAStartup(MAKEWORD(2, 2), &wsa) == 0;

    std::vector<std::string> bindIps;
    for (const auto& ad : ot::core::listLanAdapters()) {
        if (!ad.ip.empty()) bindIps.push_back(ad.ip);
    }
    if (bindIps.empty()) bindIps.push_back("0.0.0.0");

    enum class SockKind { Ssdp, Mdns };
    struct ProbeSock {
        SOCKET s = INVALID_SOCKET;
        SockKind kind = SockKind::Ssdp;
    };
    std::vector<ProbeSock> sockets;

    sockaddr_in ssdpAddr{};
    ssdpAddr.sin_family = AF_INET;
    ssdpAddr.sin_port = ::htons(kSsdpPort);
    ::inet_pton(AF_INET, kSsdpAddress, &ssdpAddr.sin_addr);

    sockaddr_in mdnsAddr{};
    mdnsAddr.sin_family = AF_INET;
    mdnsAddr.sin_port = ::htons(kMdnsPort);
    ::inet_pton(AF_INET, kMdnsAddress, &mdnsAddr.sin_addr);

    const std::string qMedia = buildSsdpSearch(kMediaRendererTarget, 2);
    const std::string qSonos = buildSsdpSearch(kZonePlayerTarget, 2);
    const std::vector<uint8_t> qMdns = buildMdnsPtrQuery();

    for (const auto& ip : bindIps) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = 0;
        ::inet_pton(AF_INET, ip.c_str(), &local.sin_addr);

        SOCKET sSsdp = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sSsdp != INVALID_SOCKET) {
            u_long nb = 1;
            BOOL bcast = TRUE;
            ::setsockopt(sSsdp, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
            ::ioctlsocket(sSsdp, FIONBIO, &nb);
            if (::bind(sSsdp, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0) {
                ::sendto(sSsdp, qMedia.data(), static_cast<int>(qMedia.size()), 0,
                         reinterpret_cast<const sockaddr*>(&ssdpAddr), sizeof(ssdpAddr));
                ::sendto(sSsdp, qSonos.data(), static_cast<int>(qSonos.size()), 0,
                         reinterpret_cast<const sockaddr*>(&ssdpAddr), sizeof(ssdpAddr));
                sockets.push_back({sSsdp, SockKind::Ssdp});
            } else {
                ::closesocket(sSsdp);
            }
        }

        SOCKET sMdns = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sMdns != INVALID_SOCKET) {
            u_long nb = 1;
            ::ioctlsocket(sMdns, FIONBIO, &nb);
            if (::bind(sMdns, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0) {
                ::sendto(sMdns, reinterpret_cast<const char*>(qMdns.data()), static_cast<int>(qMdns.size()), 0,
                         reinterpret_cast<const sockaddr*>(&mdnsAddr), sizeof(mdnsAddr));
                sockets.push_back({sMdns, SockKind::Mdns});
            } else {
                ::closesocket(sMdns);
            }
        }
    }

    std::vector<CastDevice> found;
    std::unordered_set<std::string> seenLocations;
    std::vector<std::string> pendingLocations;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds((std::max)(200, timeoutMs));
    while (!sockets.empty() && (!cancel || !cancel->load(std::memory_order_relaxed))) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) break;
        const int rem =
            (std::min)(150, static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
        std::vector<WSAPOLLFD> fds;
        fds.reserve(sockets.size());
        for (const auto& ps : sockets) fds.push_back({ps.s, POLLRDNORM, 0});
        if (::WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), rem) <= 0) continue;

        for (std::size_t i = 0; i < fds.size(); ++i) {
            if ((fds[i].revents & POLLRDNORM) == 0) continue;
            uint8_t buf[4096];
            sockaddr_in peer{};
            int peerLen = sizeof(peer);
            const int n =
                ::recvfrom(sockets[i].s, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                           reinterpret_cast<sockaddr*>(&peer), &peerLen);
            if (n <= 0) continue;

            char ipBuf[64]{};
            ::inet_ntop(AF_INET, &peer.sin_addr, ipBuf, sizeof(ipBuf));
            if (sockets[i].kind == SockKind::Ssdp) {
                const auto rep = parseSsdpReply(std::string_view(reinterpret_cast<const char*>(buf), static_cast<std::size_t>(n)));
                constexpr std::size_t kMaxSsdpLocations = 32;
                if (rep && pendingLocations.size() < kMaxSsdpLocations &&
                    isApprovedSsdpLocation(rep->location, ipBuf) && seenLocations.insert(lowerAscii(rep->location)).second) {
                    pendingLocations.push_back(rep->location);
                }
            } else {
                auto devs = parseMdnsCastDevices(buf, static_cast<std::size_t>(n), ipBuf);
                for (auto& d : devs) found.push_back(std::move(d));
            }
        }
    }

    for (const auto& ps : sockets) ::closesocket(ps.s);
    if (wsaOk) ::WSACleanup();

    for (const auto& loc : pendingLocations) {
        if (cancel && cancel->load(std::memory_order_relaxed)) break;
        std::optional<std::string> xml;
        if (xmlFetcher) {
            xml = xmlFetcher(loc);
        } else {
            const auto res = lanHttpRequest("GET", loc, {}, {}, {}, 2000);
            if (res.ok()) xml = res.body;
        }
        if (xml) {
            if (auto dev = parseUpnpDescription(*xml, loc)) found.push_back(std::move(*dev));
        }
    }
    return sortAndFilter(std::move(found));
}

} // namespace ot::cast
