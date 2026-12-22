#include "core/Http.h"
#include "core/DownloadLimit.h"

#include "core/Log.h"
#include "core/Secret.h"
#include "core/Settings.h"
#include "core/Socks5Bridge.h"
#include "core/Util.h"
#include "core/Version.h"

#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <optional>
#include <unordered_set>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ws2_32.lib")

namespace ot::core {

namespace {

struct ParsedUrl {
    std::wstring scheme;
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool hasCredentials = false;
    bool valid = false;
};

ParsedUrl parseUrl(std::string_view url) {
    ParsedUrl out;
    const std::wstring wide = toWide(url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof components;
    components.dwSchemeLength = static_cast<DWORD>(-1);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    components.dwUserNameLength = static_cast<DWORD>(-1);
    components.dwPasswordLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &components)) return out;

    out.scheme.assign(components.lpszScheme, components.dwSchemeLength);
    std::transform(out.scheme.begin(), out.scheme.end(), out.scheme.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    out.host.assign(components.lpszHostName, components.dwHostNameLength);
    out.path.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength > 0) out.path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    out.port = components.nPort;
    out.hasCredentials = components.dwUserNameLength > 0 || components.dwPasswordLength > 0;
    out.valid = !out.host.empty();
    return out;
}

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

bool isPrivateOrReservedV6(const IN6_ADDR& address) {
    return PublicHostGuard::isPrivateOrReservedV6Bytes(address.u.Byte);
}

std::optional<std::wstring> combineRedirectUrl(std::wstring_view baseUrl, std::wstring_view location) {
    if (location.empty()) return std::nullopt;
    URL_COMPONENTS absolute{};
    absolute.dwStructSize = sizeof(absolute);
    absolute.dwSchemeLength = static_cast<DWORD>(-1);
    absolute.dwHostNameLength = static_cast<DWORD>(-1);
    if (::WinHttpCrackUrl(std::wstring(location).c_str(), static_cast<DWORD>(location.size()), 0, &absolute) &&
        absolute.dwSchemeLength > 0)
        return std::wstring(location);

    URL_COMPONENTS base{};
    base.dwStructSize = sizeof(base);
    base.dwSchemeLength = static_cast<DWORD>(-1);
    base.dwHostNameLength = static_cast<DWORD>(-1);
    base.dwUrlPathLength = static_cast<DWORD>(-1);
    base.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(std::wstring(baseUrl).c_str(), static_cast<DWORD>(baseUrl.size()), 0, &base))
        return std::nullopt;
    const std::wstring scheme(base.lpszScheme, base.dwSchemeLength);
    if (location.starts_with(L"//")) return scheme + L":" + std::wstring(location);

    std::wstring host(base.lpszHostName, base.dwHostNameLength);
    if (host.find(L':') != std::wstring::npos && (host.empty() || host.front() != L'[')) host = L"[" + host + L"]";
    std::wstring origin = scheme + L"://" + host;
    const INTERNET_PORT defaultPort = lower(scheme) == L"https" ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
    if (base.nPort != defaultPort) origin += L":" + std::to_wstring(base.nPort);

    std::wstring path(base.lpszUrlPath, base.dwUrlPathLength);
    if (path.empty()) path = L"/";
    const std::wstring extra = base.dwExtraInfoLength > 0
                                   ? std::wstring(base.lpszExtraInfo, base.dwExtraInfoLength)
                                   : std::wstring{};
    if (location.front() == L'#') return origin + path + extra + std::wstring(location);
    if (location.front() == L'?') return origin + path + std::wstring(location);

    std::wstring relativePath(location);
    const size_t fragment = relativePath.find(L'#');
    if (fragment != std::wstring::npos) relativePath.resize(fragment);
    std::wstring queryString;
    const size_t queryStart = relativePath.find(L'?');
    if (queryStart != std::wstring::npos) {
        queryString = relativePath.substr(queryStart);
        relativePath.resize(queryStart);
    }
    std::wstring combinedPath;
    if (relativePath.starts_with(L"/")) {
        combinedPath = relativePath;
    } else {
        if (relativePath.starts_with(L"?")) return origin + path + relativePath;
        const size_t slash = path.find_last_of(L'/');
        const std::wstring directory = slash == std::wstring::npos ? L"/" : path.substr(0, slash + 1);
        combinedPath = directory + relativePath;
    }

    std::vector<std::wstring> segments;
    size_t offset = 0;
    while (offset <= combinedPath.size()) {
        size_t end = combinedPath.find(L'/', offset);
        if (end == std::wstring::npos) end = combinedPath.size();
        const std::wstring segment = combinedPath.substr(offset, end - offset);
        if (segment == L"..") {
            if (!segments.empty()) segments.pop_back();
        } else if (!segment.empty() && segment != L".") {
            segments.push_back(segment);
        }
        offset = end + 1;
    }
    std::wstring normalized = L"/";
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i) normalized += L"/";
        normalized += segments[i];
    }
    if (combinedPath.ends_with(L"/") && !normalized.ends_with(L"/")) normalized += L"/";
    normalized += queryString;
    return origin + normalized;
}

std::wstring urlOrigin(std::wstring_view url) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(std::wstring(url).c_str(), static_cast<DWORD>(url.size()), 0, &parts)) return {};
    const std::wstring scheme(parts.lpszScheme, parts.dwSchemeLength);
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    return lower(scheme + L"://" + host + L":" + std::to_wstring(parts.nPort));
}

std::wstring stripCredentialHeaders(std::wstring_view headers) {
    std::wstring result;
    size_t start = 0;
    while (start < headers.size()) {
        size_t end = headers.find(L"\r\n", start);
        if (end == std::wstring_view::npos) end = headers.size();
        const std::wstring_view line = headers.substr(start, end - start);
        const size_t colon = line.find(L':');
        const std::wstring name = colon == std::wstring_view::npos ? L"" : lower(std::wstring(line.substr(0, colon)));
        const bool credential = name == L"authorization" || name == L"cookie" || name == L"proxy-authorization";
        if (!credential && !line.empty()) result.append(line).append(L"\r\n");
        start = end + 2;
    }
    return result;
}

bool isRedirectStatus(DWORD status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

std::optional<std::wstring> queryLocation(HINTERNET request) {
    DWORD bytes = 0;
    ::WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes,
                          WINHTTP_NO_HEADER_INDEX);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(wchar_t)) return std::nullopt;
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes,
                               WINHTTP_NO_HEADER_INDEX))
        return std::nullopt;
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value.empty() ? std::nullopt : std::optional<std::wstring>(std::move(value));
}

std::wstring queryHeaderText(HINTERNET request, DWORD query) {
    DWORD bytes = 0;
    ::WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(wchar_t)) return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes,
                               WINHTTP_NO_HEADER_INDEX))
        return {};
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

std::wstring queryCustomHeaderText(HINTERNET request, const wchar_t* name) {
    DWORD bytes = 0;
    ::WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(wchar_t)) return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (!::WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name, value.data(), &bytes,
                               WINHTTP_NO_HEADER_INDEX))
        return {};
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET value) : handle(value) {}
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    WinHttpHandle(WinHttpHandle&& other) noexcept : handle(std::exchange(other.handle, nullptr)) {}
    WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
        if (this != &other) {
            if (handle) ::WinHttpCloseHandle(handle);
            handle = std::exchange(other.handle, nullptr);
        }
        return *this;
    }
    ~WinHttpHandle() {
        if (handle) ::WinHttpCloseHandle(handle);
    }
};

struct ProxyConfig {
    bool useSystem = true;
    bool enabled = false;
    bool bypassLocal = false;
    std::wstring server;      // WinHTTP named proxy target ("host:port" for HTTP)
    std::wstring user;
    std::wstring password;
    std::wstring description = L"system";

    ~ProxyConfig() {
        if (!password.empty()) ::SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
        if (!user.empty()) ::SecureZeroMemory(user.data(), user.size() * sizeof(wchar_t));
    }
};

ProxyConfig readProxyConfig() {
    ProxyConfig config;
    const Settings& settings = Settings::get();
    const std::string mode = settings.proxyMode();

    if (mode == "off") {
        Socks5Bridge::get().stop();
        config.useSystem = false;
        config.enabled = false;
        config.description = L"off";
        return config;
    }
    if (mode != "http" && mode != "socks5") {
        Socks5Bridge::get().stop();
        config.description = L"system";
        return config;
    }

    const std::string host = settings.text("proxyHost");
    const int port = settings.integer("proxyPort");
    if (host.empty() || port <= 0 || port > 65535) {
        Socks5Bridge::get().stop();
        config.description = L"system";
        return config;
    }

    config.useSystem = false;
    config.enabled = true;
    config.bypassLocal = settings.flag("proxyBypassLocal");
    const std::wstring hostPort = toWide(host) + L":" + std::to_wstring(port);
    config.user = toWide(settings.text("proxyUser"));
    if (!config.user.empty()) {
        if (const auto secret = Secret::read(AppPaths::get().proxySecrets)) config.password = toWide(*secret);
    }
    if (mode == "socks5") {
        // WinHTTP does not support socks5:// directly; tunnel through local loopback HTTP-to-SOCKS5 bridge
        // authenticated by a per-session CSPRNG loopback Proxy-Authorization token.
        const auto [localEndpoint, localToken] = Socks5Bridge::get().ensureEndpointWithToken(
            host, port, toUtf8(config.user), toUtf8(config.password));
        config.server = localEndpoint.empty() ? L"omnitune-proxy-unavailable.invalid:9" : toWide(localEndpoint);
        config.user = localToken.empty() ? std::wstring{} : L"ot";
        config.password = toWide(localToken);
        config.description = L"socks5://" + hostPort;
    } else {
        Socks5Bridge::get().stop();
        config.server = hostPort;
        config.description = L"http://" + hostPort;
    }
    return config;
}

void applyProxyOptions(HINTERNET session, const ProxyConfig& proxy) {
    if (!session || !proxy.enabled) return;
    std::wstring bypass = HttpClient::proxyBypassList(proxy.bypassLocal);
    WINHTTP_PROXY_INFO info{};
    info.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    info.lpszProxy = const_cast<wchar_t*>(proxy.server.c_str());
    info.lpszProxyBypass = bypass.empty() ? WINHTTP_NO_PROXY_BYPASS : bypass.data();
    ::WinHttpSetOption(session, WINHTTP_OPTION_PROXY, &info, sizeof(info));
}

void applyRequestProxyCredentials(HINTERNET request, const ProxyConfig& proxy) {
    if (!request || !proxy.enabled || proxy.user.empty()) return;
    ::WinHttpSetOption(request, WINHTTP_OPTION_PROXY_USERNAME, const_cast<wchar_t*>(proxy.user.c_str()),
                       static_cast<DWORD>(proxy.user.size()));
    if (!proxy.password.empty()) {
        ::WinHttpSetOption(request, WINHTTP_OPTION_PROXY_PASSWORD, const_cast<wchar_t*>(proxy.password.c_str()),
                           static_cast<DWORD>(proxy.password.size()));
    }
}

struct OpenedRequest {
    WinHttpHandle directSession;
    WinHttpHandle connection;
    WinHttpHandle request;
    DWORD status = 0;
    std::wstring finalUrl;
    std::wstring contentType;
    std::wstring etag;
    std::wstring retryAfter;
};

bool openSafeRequest(HINTERNET session, const ProxyConfig& proxy, std::string_view method, std::wstring currentUrl,
                     const std::wstring& headers, std::string_view body, OpenedRequest& opened, std::string& error) {
    std::unordered_set<std::wstring> visited;
    visited.insert(lower(currentUrl));
    std::wstring currentOrigin = urlOrigin(currentUrl);
    std::wstring requestHeaders = headers;
    std::string activeMethod(method.empty() ? std::string_view("GET") : method);
    std::string activeBody(body);
    for (int hop = 0; hop <= 5; ++hop) {
        const ParsedUrl parsed = parseUrl(toUtf8(currentUrl));
        if (!parsed.valid || parsed.hasCredentials) {
            error = "invalid URL or credentials in URL are blocked";
            return false;
        }
        const bool isSocks5 = proxy.enabled && proxy.description.rfind(L"socks5://", 0) == 0;
        IN_ADDR literal4{};
        IN6_ADDR literal6{};
        std::wstring host = parsed.host;
        if (host.size() >= 2 && host.front() == L'[' && host.back() == L']') host = host.substr(1, host.size() - 2);
        const bool isLiteral4 = ::InetPtonW(AF_INET, host.c_str(), &literal4) == 1;
        const bool isLiteral6 = !isLiteral4 && ::InetPtonW(AF_INET6, host.c_str(), &literal6) == 1;
        const bool literal = isLiteral4 || isLiteral6;

        std::wstring pinnedAddress;
        if (isSocks5) {
            // Avoid leaking hostnames via local DNS when tunneling through SOCKS5.
            if (!PublicHostGuard::isAllowedScheme(toUtf8(parsed.scheme))) {
                error = "blocked by PublicHostGuard: disallowed scheme";
                return false;
            }
            const std::wstring lowerHost = lower(host);
            if (lowerHost == L"localhost" || lowerHost.ends_with(L".localhost") ||
                (isLiteral4 && PublicHostGuard::isPrivateOrReservedIp(ntohl(literal4.S_un.S_addr))) ||
                (isLiteral6 && isPrivateOrReservedV6(literal6))) {
                error = "blocked by PublicHostGuard: private or loopback host";
                return false;
            }
        } else {
            const auto guard = PublicHostGuard::validateAndResolve(toUtf8(currentUrl), pinnedAddress);
            if (!guard.allowed) {
                error = "blocked by PublicHostGuard: " + guard.reason;
                return false;
            }
            if (pinnedAddress.empty()) { error = "could not resolve a public address"; return false; }
        }

        // Preserve explicit user-configured proxies AND configured OS/system proxies for hostnames.
        bool systemProxyConfigured = false;
        if (proxy.useSystem) {
            WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ieCfg{};
            if (::WinHttpGetIEProxyConfigForCurrentUser(&ieCfg)) {
                systemProxyConfigured = ieCfg.fAutoDetect || ieCfg.lpszAutoConfigUrl != nullptr ||
                                        ieCfg.lpszProxy != nullptr;
                if (ieCfg.lpszAutoConfigUrl) ::GlobalFree(ieCfg.lpszAutoConfigUrl);
                if (ieCfg.lpszProxy) ::GlobalFree(ieCfg.lpszProxy);
                if (ieCfg.lpszProxyBypass) ::GlobalFree(ieCfg.lpszProxyBypass);
            }
        }
        const bool pinDirect = !proxy.enabled && !systemProxyConfigured;
        WinHttpHandle direct;
        HINTERNET requestSession = session;
        if (pinDirect && !literal) {
            direct = WinHttpHandle(::WinHttpOpen(L"OmniTune/" OT_APP_VERSION_WIDE, WINHTTP_ACCESS_TYPE_NO_PROXY,
                                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
            if (!direct.handle) { error = "could not open pinned direct session"; return false; }
            ::WinHttpSetTimeouts(direct.handle, 15000, 15000, 30000, 30000);
            requestSession = direct.handle;
        }
        WinHttpHandle connection(::WinHttpConnect(requestSession, parsed.host.c_str(), parsed.port, 0));
        if (!connection.handle) {
            error = "WinHttpConnect failed";
            return false;
        }
        const std::wstring wideMethod = toWide(activeMethod);
        const wchar_t* acceptTypes[] = {L"*/*", nullptr};
        WinHttpHandle request(::WinHttpOpenRequest(connection.handle, wideMethod.c_str(), parsed.path.c_str(), nullptr,
            WINHTTP_NO_REFERER, acceptTypes, parsed.scheme == L"https" ? WINHTTP_FLAG_SECURE : 0));
        if (!request.handle) {
            error = "WinHttpOpenRequest failed";
            return false;
        }
        if (pinDirect) {
            if (!::WinHttpSetOption(request.handle, WINHTTP_OPTION_RESOLUTION_HOSTNAME,
                                    const_cast<wchar_t*>(pinnedAddress.c_str()),
                                    static_cast<DWORD>((pinnedAddress.size() + 1) * sizeof(wchar_t)))) {
                error = "could not pin the HTTP destination";
                return false;
            }
        }
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!::WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy))) {
            error = "could not disable automatic HTTP redirects";
            return false;
        }
        if (proxy.enabled) applyRequestProxyCredentials(request.handle, proxy);
        const void* payload = activeBody.empty() ? WINHTTP_NO_REQUEST_DATA : activeBody.data();
        const DWORD payloadBytes = static_cast<DWORD>(activeBody.size());
        if (!::WinHttpSendRequest(request.handle, requestHeaders.c_str(), static_cast<DWORD>(-1),
                                  const_cast<void*>(payload), payloadBytes, payloadBytes, 0) ||
            !::WinHttpReceiveResponse(request.handle, nullptr)) {
            error = "request failed (error " + std::to_string(::GetLastError()) + ")";
            return false;
        }
        DWORD status = 0;
        DWORD size = sizeof(status);
        ::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (isRedirectStatus(status) && (activeMethod == "GET" || activeMethod == "HEAD" || status == 303)) {
            const auto location = queryLocation(request.handle);
            if (location) {
                if (hop == 5) {
                    error = "too many HTTP redirects";
                    return false;
                }
                const auto next = combineRedirectUrl(currentUrl, *location);
                if (!next) {
                    error = "HTTP redirect contained an invalid Location URL";
                    return false;
                }
                const ParsedUrl nextParsed = parseUrl(toUtf8(*next));
                if (!nextParsed.valid || nextParsed.hasCredentials) {
                    error = "HTTP redirect target is invalid or contains credentials";
                    return false;
                }
                if (parsed.scheme == L"https" && nextParsed.scheme == L"http") {
                    error = "HTTPS to HTTP redirect downgrade blocked";
                    return false;
                }
                const std::wstring key = lower(*next);
                if (!visited.insert(key).second) {
                    error = "HTTP redirect loop detected";
                    return false;
                }
                const std::wstring nextOrigin = urlOrigin(*next);
                if (!nextOrigin.empty() && !currentOrigin.empty() && nextOrigin != currentOrigin)
                    requestHeaders = stripCredentialHeaders(requestHeaders);
                if (status == 303) {
                    activeMethod = "GET";
                    activeBody.clear();
                }
                currentOrigin = nextOrigin;
                currentUrl = *next;
                continue;
            }
        }
        opened.directSession = std::move(direct);
        opened.connection = std::move(connection);
        opened.request = std::move(request);
        opened.status = status;
        opened.finalUrl = currentUrl;
        opened.contentType = queryHeaderText(opened.request.handle, WINHTTP_QUERY_CONTENT_TYPE);
        opened.etag = queryHeaderText(opened.request.handle, WINHTTP_QUERY_ETAG);
        opened.retryAfter = queryHeaderText(opened.request.handle, WINHTTP_QUERY_RETRY_AFTER);
        return true;
    }
    error = "too many HTTP redirects";
    return false;
}

} // namespace

// ---- PublicHostGuard -------------------------------------------------------------------------------

bool PublicHostGuard::isAllowedScheme(std::string_view scheme) {
    std::string lowered(scheme);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered == "http" || lowered == "https";
}

bool PublicHostGuard::isPrivateOrReservedV6Bytes(const uint8_t bytes[16]) {
    if (!bytes) return true;
    IN6_ADDR address{};
    std::memcpy(&address.u.Byte, bytes, 16);
    if (IN6_IS_ADDR_V4MAPPED(&address)) {
        uint32_t mapped = 0;
        std::memcpy(&mapped, &address.u.Byte[12], sizeof(mapped));
        return PublicHostGuard::isPrivateOrReservedIp(ntohl(mapped));
    }
    if (IN6_IS_ADDR_UNSPECIFIED(&address) || IN6_IS_ADDR_LOOPBACK(&address) ||
        IN6_IS_ADDR_LINKLOCAL(&address) || IN6_IS_ADDR_SITELOCAL(&address) || IN6_IS_ADDR_MULTICAST(&address) ||
        (address.u.Byte[0] & 0xFE) == 0xFC)
        return true;
    // Deprecated IPv4-compatible IPv6 ::/96.
    bool zeroPrefix96 = true;
    for (int i = 0; i < 12; ++i) {
        if (address.u.Byte[i] != 0) { zeroPrefix96 = false; break; }
    }
    if (zeroPrefix96) return true;
    // RFC 6666 discard-only prefix 100::/64.
    if (address.u.Byte[0] == 0x01 && address.u.Byte[1] == 0x00 &&
        address.u.Byte[2] == 0x00 && address.u.Byte[3] == 0x00 &&
        address.u.Byte[4] == 0x00 && address.u.Byte[5] == 0x00 &&
        address.u.Byte[6] == 0x00 && address.u.Byte[7] == 0x00)
        return true;
    // RFC 6052 well-known NAT64 64:ff9b::/96 and RFC 8215 local-use NAT64 64:ff9b:1::/48.
    if (address.u.Byte[0] == 0x00 && address.u.Byte[1] == 0x64 &&
        address.u.Byte[2] == 0xFF && address.u.Byte[3] == 0x9B) {
        if (address.u.Byte[4] == 0x00 && address.u.Byte[5] == 0x01) return true;
        bool nat64Zero = true;
        for (int i = 4; i < 12; ++i) {
            if (address.u.Byte[i] != 0) { nat64Zero = false; break; }
        }
        if (nat64Zero) return true;
    }
    // Teredo tunneling 2001::/32 and 6to4 tunneling 2002::/16 can encapsulate private IPv4 targets.
    if (address.u.Byte[0] == 0x20 && address.u.Byte[1] == 0x01 &&
        address.u.Byte[2] == 0x00 && address.u.Byte[3] == 0x00)
        return true;
    if (address.u.Byte[0] == 0x20 && address.u.Byte[1] == 0x02)
        return true;
    // Documentation range 2001:db8::/32 is not globally routable.
    return address.u.Byte[0] == 0x20 && address.u.Byte[1] == 0x01 &&
           address.u.Byte[2] == 0x0D && address.u.Byte[3] == 0xB8;
}

bool PublicHostGuard::isPrivateOrReservedIp(uint32_t ip) {
    const auto inRange = [ip](uint32_t base, uint32_t mask) { return (ip & mask) == base; };
    if (inRange(0x00000000u, 0xFF000000u)) return true;   // 0.0.0.0/8
    if (inRange(0x0A000000u, 0xFF000000u)) return true;   // 10/8
    if (inRange(0x7F000000u, 0xFF000000u)) return true;   // loopback
    if (inRange(0xA9FE0000u, 0xFFFF0000u)) return true;   // link-local
    if (inRange(0xAC100000u, 0xFFF00000u)) return true;   // 172.16/12
    if (inRange(0xC0A80000u, 0xFFFF0000u)) return true;   // 192.168/16
    if (inRange(0xC0000000u, 0xFFFFFF00u)) return true;   // 192.0.0/24
    if (inRange(0xC6120000u, 0xFFFE0000u)) return true;   // 198.18/15 benchmarking
    if (inRange(0x64400000u, 0xFFC00000u)) return true;   // 100.64/10 carrier NAT
    if (inRange(0xE0000000u, 0xF0000000u)) return true;   // multicast
    if (inRange(0xF0000000u, 0xF0000000u)) return true;   // reserved
    if (ip == 0xFFFFFFFFu) return true;                   // broadcast
    return false;
}

UrlCheck PublicHostGuard::validateAndResolve(std::string_view url, std::wstring& pinnedAddressOut) {
    pinnedAddressOut.clear();
    const ParsedUrl parsed = parseUrl(url);
    if (!parsed.valid) return {false, "invalid url"};
    if (parsed.hasCredentials) return {false, "credentials in URL are not allowed"};

    const std::string scheme = toUtf8(parsed.scheme);
    if (!isAllowedScheme(scheme)) return {false, "scheme not allowed"};

    std::wstring host = lower(parsed.host);
    while (!host.empty() && host.back() == L'.') host.pop_back();
    if (host.size() >= 2 && host.front() == L'[' && host.back() == L']') host = host.substr(1, host.size() - 2);

    if (host == L"localhost" || host.ends_with(L".localhost") || host.ends_with(L".local") ||
        host.ends_with(L".internal"))
        return {false, "private host name is not allowed"};

    // Literal IPv4?
    IN_ADDR v4{};
    if (::InetPtonW(AF_INET, host.c_str(), &v4) == 1) {
        const uint32_t ip = ntohl(v4.S_un.S_addr);
        if (isPrivateOrReservedIp(ip)) return {false, "private or reserved address"};
        pinnedAddressOut = host;
        return {true, {}};
    }

    // Literal IPv6?
    IN6_ADDR v6{};
    if (::InetPtonW(AF_INET6, host.c_str(), &v6) == 1) {
        if (isPrivateOrReservedV6(v6)) return {false, "private or reserved address"};
        pinnedAddressOut = host;
        return {true, {}};
    }

    // Name: resolve ONCE, reject if ANY answer is private, and return the pinned numeric address.
    ADDRINFOW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    ADDRINFOW* result = nullptr;
    const std::wstring port = std::to_wstring(parsed.port ? parsed.port : (parsed.scheme == L"https" ? 443 : 80));
    if (::GetAddrInfoW(host.c_str(), port.c_str(), &hints, &result) != 0 || !result)
        return {false, "host could not be resolved"};

    UrlCheck check{true, {}};
    std::wstring picked;
    for (ADDRINFOW* entry = result; entry; entry = entry->ai_next) {
        wchar_t buf[INET6_ADDRSTRLEN]{};
        if (entry->ai_family == AF_INET && entry->ai_addrlen >= sizeof(sockaddr_in)) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(entry->ai_addr);
            if (isPrivateOrReservedIp(ntohl(sa->sin_addr.S_un.S_addr))) {
                check = {false, "host resolves to a private address"};
                break;
            }
            if (picked.empty() && ::InetNtopW(AF_INET, const_cast<IN_ADDR*>(&sa->sin_addr), buf, INET6_ADDRSTRLEN))
                picked = buf;
        } else if (entry->ai_family == AF_INET6 && entry->ai_addrlen >= sizeof(sockaddr_in6)) {
            const auto* sa = reinterpret_cast<const sockaddr_in6*>(entry->ai_addr);
            if (isPrivateOrReservedV6(sa->sin6_addr)) {
                check = {false, "host resolves to a private address"};
                break;
            }
            if (picked.empty() && ::InetNtopW(AF_INET6, const_cast<IN6_ADDR*>(&sa->sin6_addr), buf, INET6_ADDRSTRLEN))
                picked = buf;
        } else {
            check = {false, "host returned an unsupported address family"};
            break;
        }
    }
    ::FreeAddrInfoW(result);
    if (check.allowed) {
        if (picked.empty()) return {false, "host could not be resolved"};
        pinnedAddressOut = std::move(picked);
    }
    return check;
}

UrlCheck PublicHostGuard::validateUrl(std::string_view url) {
    std::wstring unusedPinned;
    return validateAndResolve(url, unusedPinned);
}

// ---- HttpClient ------------------------------------------------------------------------------------

HttpClient& HttpClient::get() {
    static HttpClient instance;
    static std::once_flag initOnce;
    std::call_once(initOnce, [] {
        WSADATA data{};
        ::WSAStartup(MAKEWORD(2, 2), &data);
        instance.rebuild();
    });
    return instance;
}

void HttpClient::rebuild() {
    std::string description = toUtf8(readProxyConfig().description);
    {
        std::lock_guard lock(_mutex);
        _proxyDescription = std::move(description);
    }
    _proxyGeneration.fetch_add(1, std::memory_order_release);
}

std::string HttpClient::proxyDescription() const {
    std::lock_guard lock(_mutex);
    return _proxyDescription;
}

void* HttpClient::openWinHttpSession(const wchar_t* userAgent, unsigned long flags, uint64_t* generationOut) const {
    if (generationOut) *generationOut = proxyGeneration();
    const ProxyConfig proxy = readProxyConfig();
    const DWORD access = proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
    HINTERNET session = ::WinHttpOpen(userAgent ? userAgent : L"OmniTune/" OT_APP_VERSION_WIDE, access,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, flags);
    if (!session) return nullptr;
    applyProxyOptions(session, proxy);
    return session;
}

bool HttpClient::hasExplicitProxy() const {
    const std::string desc = proxyDescription();
    return desc.starts_with("http://") || desc.starts_with("socks5://");
}

void HttpClient::applyProxyCredentials(void* request) const {
    if (!request) return;
    const ProxyConfig proxy = readProxyConfig();
    applyRequestProxyCredentials(static_cast<HINTERNET>(request), proxy);
}

std::wstring HttpClient::proxyBypassList(bool bypassLocal) {
    return bypassLocal ? L"<local>" : std::wstring{};
}

std::wstring HttpClient::buildRequestHeaders(
    std::span<const std::pair<std::string_view, std::string_view>> defaults,
    const std::vector<std::pair<std::string, std::string>>& overrides) {
    const auto lowerName = [](std::string_view name) {
        std::string out(name);
        for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return out;
    };
    const auto sanitizeValue = [](std::string_view value) {
        std::string out;
        out.reserve(value.size());
        for (char ch : value) {
            if (ch != '\r' && ch != '\n') out.push_back(ch);
        }
        return out;
    };
    std::vector<std::pair<std::string, std::string>> merged;
    merged.reserve(defaults.size() + overrides.size());
    const auto upsert = [&](std::string_view name, std::string_view value) {
        if (name.empty()) return;
        const std::string key = lowerName(name);
        std::string clean = sanitizeValue(value);
        for (auto& existing : merged) {
            if (lowerName(existing.first) == key) {
                existing.second = std::move(clean);
                return;
            }
        }
        merged.emplace_back(std::string(name), std::move(clean));
    };
    for (const auto& [name, value] : defaults) upsert(name, value);
    for (const auto& [name, value] : overrides) upsert(name, value);
    std::wstring block;
    for (const auto& [name, value] : merged) block += toWide(name + ": " + value) + L"\r\n";
    return block;
}

namespace {

std::string readAll(HINTERNET request, int64_t maxBytes, bool* overflow) {
    std::string body;
    char buffer[16384];
    for (;;) {
        DWORD read = 0;
        if (!::WinHttpReadData(request, buffer, sizeof buffer, &read)) break;
        if (read == 0) break;
        if (maxBytes > 0 && static_cast<int64_t>(body.size() + read) > maxBytes) {
            body.append(buffer, static_cast<size_t>(maxBytes - static_cast<int64_t>(body.size())));
            if (overflow) *overflow = true;
            break;
        }
        body.append(buffer, read);
    }
    return body;
}

} // namespace

HttpResponse HttpClient::get(std::string_view url,
                             const std::vector<std::pair<std::string, std::string>>& headers) {
    return request("GET", url, headers, {});
}

HttpResponse HttpClient::request(std::string_view method, std::string_view url,
                                 const std::vector<std::pair<std::string, std::string>>& headers,
                                 std::string_view body) {
    HttpResponse response;
    const ProxyConfig proxy = readProxyConfig();
    WinHttpHandle session{::WinHttpOpen(L"OmniTune/" OT_APP_VERSION_WIDE, proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) {
        response.error = "WinHttpOpen failed";
        return response;
    }
    ::WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 30000);

    applyProxyOptions(session.handle, proxy);

    constexpr std::pair<std::string_view, std::string_view> kDefaults[] = {
        {"User-Agent",
         "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
         "OmniTune/" OT_APP_VERSION " Chrome/131.0.0.0 Safari/537.36"},
        {"Accept-Language", "en-US,en;q=0.9"},
    };
    const std::wstring headerBlock = buildRequestHeaders(kDefaults, headers);

    OpenedRequest opened;
    if (!openSafeRequest(session.handle, proxy, method, toWide(url), headerBlock, body, opened, response.error))
        return response;
    response.status = static_cast<int>(opened.status);
    response.finalUrl = toUtf8(opened.finalUrl);
    response.contentType = toUtf8(opened.contentType);
    response.etag = toUtf8(opened.etag);
    response.retryAfter = toUtf8(opened.retryAfter);
    const auto parseIntHeader = [](HINTERNET reqHandle, const wchar_t* name) -> int {
        const std::string raw = toUtf8(queryCustomHeaderText(reqHandle, name));
        if (raw.empty()) return -1;
        int parsed = -1;
        const auto [end, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), parsed);
        return (ec == std::errc{} && end == raw.data() + raw.size()) ? parsed : -1;
    };
    response.rateLimitRemaining = parseIntHeader(opened.request.handle, L"X-RateLimit-Remaining");
    response.rateLimitResetIn = parseIntHeader(opened.request.handle, L"X-RateLimit-Reset-In");
    response.body = readAll(opened.request.handle, 32ll << 20, nullptr);
    response.bytes = static_cast<int64_t>(response.body.size());
    return response;
}

bool HttpClient::stream(std::string_view url,
                        const std::vector<std::pair<std::string, std::string>>& headers,
                        const std::function<bool(const HttpStreamInfo&)>& onHeaders,
                        const std::function<bool(std::span<const uint8_t>)>& onChunk,
                        const std::function<bool()>& shouldStop, std::string* error) {
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (shouldStop && shouldStop()) return true;
    if (!onHeaders || !onChunk) return fail("stream response callbacks are required");

    const ProxyConfig proxy = readProxyConfig();
    WinHttpHandle session{::WinHttpOpen(L"OmniTune/" OT_APP_VERSION_WIDE, proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) return fail("WinHttpOpen failed");
    ::WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 1000);

    applyProxyOptions(session.handle, proxy);

    constexpr std::pair<std::string_view, std::string_view> kDefaults[] = {
        {"User-Agent",
         "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
         "OmniTune/" OT_APP_VERSION " Chrome/131.0.0.0 Safari/537.36"},
        {"Accept", "*/*"},
        {"Accept-Language", "en-US,en;q=0.9"},
    };
    const std::wstring headerBlock = buildRequestHeaders(kDefaults, headers);

    OpenedRequest opened;
    std::string openError;
    if (!openSafeRequest(session.handle, proxy, "GET", toWide(url), headerBlock, {}, opened, openError))
        return fail(std::move(openError));
    if (opened.status < 200 || opened.status >= 300)
        return fail("HTTP " + std::to_string(opened.status) + " from the stream host");

    HttpStreamInfo streamInfo;
    streamInfo.status = static_cast<int>(opened.status);
    streamInfo.finalUrl = toUtf8(opened.finalUrl);
    streamInfo.contentType = toUtf8(opened.contentType);
    const std::wstring lenText = queryHeaderText(opened.request.handle, WINHTTP_QUERY_CONTENT_LENGTH);
    if (!lenText.empty()) {
        const std::string lenBytes = toUtf8(lenText);
        int64_t parsedLen = -1;
        const auto [end, err] = std::from_chars(lenBytes.data(), lenBytes.data() + lenBytes.size(), parsedLen);
        if (err == std::errc{} && end == lenBytes.data() + lenBytes.size() && parsedLen >= 0)
            streamInfo.contentLength = parsedLen;
    }
    const std::wstring rangeText = queryHeaderText(opened.request.handle, WINHTTP_QUERY_CONTENT_RANGE);
    if (!rangeText.empty()) streamInfo.contentRange = toUtf8(rangeText);
    if (const auto slash = rangeText.rfind(L'/'); slash != std::wstring::npos && slash + 1 < rangeText.size()) {
        const std::string totalBytes = toUtf8(rangeText.substr(slash + 1));
        int64_t parsedTotal = -1;
        const auto [end, err] = std::from_chars(totalBytes.data(), totalBytes.data() + totalBytes.size(), parsedTotal);
        if (err == std::errc{} && end == totalBytes.data() + totalBytes.size() && parsedTotal > 0)
            streamInfo.contentRangeTotal = parsedTotal;
    }
    const std::wstring metaText = queryCustomHeaderText(opened.request.handle, L"icy-metaint");
    if (!metaText.empty()) {
        const std::string metaBytes = toUtf8(metaText);
        int parsed = 0;
        const auto [end, parseError] = std::from_chars(metaBytes.data(), metaBytes.data() + metaBytes.size(), parsed);
        if (parseError == std::errc{} && end == metaBytes.data() + metaBytes.size() && parsed > 0)
            streamInfo.icyMetaInterval = parsed;
    }
    try {
        if (!onHeaders(streamInfo)) return fail("stream response was rejected");
    } catch (...) {
        return fail("stream response callback failed");
    }

    std::array<uint8_t, 16 * 1024> buffer{};
    int consecutiveTimeouts = 0;
    for (;;) {
        if (shouldStop && shouldStop()) return true;
        DWORD read = 0;
        if (!::WinHttpReadData(opened.request.handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
            if (shouldStop && shouldStop()) return true;
            const DWORD code = ::GetLastError();
            if (code == ERROR_WINHTTP_TIMEOUT) {
                if (++consecutiveTimeouts < 30) continue;
                return fail("stream timed out");
            }
            return fail("stream read failed (error " + std::to_string(code) + ")");
        }
        consecutiveTimeouts = 0;
        if (read == 0) return true;
        try {
            if (!onChunk(std::span<const uint8_t>(buffer.data(), read))) {
                if (shouldStop && shouldStop()) return true;
                return fail("stream consumer stopped");
            }
        } catch (...) {
            return fail("stream data callback failed");
        }
    }
}

bool HttpClient::download(std::string_view url, const fs::path& dest,
                          const std::function<bool(int64_t, int64_t)>& progress, std::string* error) {
    const auto fail = [error](const std::string& message) {
        if (error) *error = message;
        Log::warn("Http", "download failed: " + message);
        return false;
    };

    const ProxyConfig proxy = readProxyConfig();
    WinHttpHandle session{::WinHttpOpen(L"OmniTune/" OT_APP_VERSION_WIDE, proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) return fail("WinHttpOpen failed");
    ::WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 30000);
    applyProxyOptions(session.handle, proxy);

    // googlevideo rejects requests without a browser identity, and honours Range for progressive reads
    // (v0.2.1's MediaStream fetches ~10 MB ranges for the same reason).
    std::wstring headers =
        L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        L"OmniTune/" OT_APP_VERSION_WIDE L" Chrome/131.0.0.0 Safari/537.36\r\n"
        L"Accept: */*\r\n"
        L"Accept-Language: en-US,en;q=0.9\r\n"
        L"Range: bytes=0-\r\n";
    OpenedRequest opened;
    std::string openError;
    if (!openSafeRequest(session.handle, proxy, "GET", toWide(url), headers, {}, opened, openError))
        return fail(openError);
    const DWORD status = opened.status;
    if (status != 200 && status != 206)
        return fail("HTTP " + std::to_string(status) + " from the media host");

    wchar_t lengthText[32]{};
    DWORD lengthSize = sizeof lengthText;
    int64_t total = -1;
    if (::WinHttpQueryHeaders(opened.request.handle, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText,
                              &lengthSize, WINHTTP_NO_HEADER_INDEX))
    {
        int64_t value = 0;
        for (wchar_t c : lengthText) {
            if (!c) break;
            if (c < L'0' || c > L'9' || value > (INT64_MAX - (c - L'0')) / 10)
                return fail("invalid content length");
            value = value * 10 + (c - L'0');
        }
        total = value;
    }

    if (total > detail::kMaxDownloadBytes) return fail("download exceeds size limit");
    std::error_code ec;
    if (dest.has_parent_path()) fs::create_directories(dest.parent_path(), ec);
    HANDLE file = ::CreateFileW(dest.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail("could not create the destination file");

    int64_t done = 0;
    bool ok = total <= detail::kMaxDownloadBytes;
    char buffer[65536];
    while (ok) {
        DWORD read = 0;
        if (!::WinHttpReadData(opened.request.handle, buffer, sizeof buffer, &read)) {
            ok = false;
            break;
        }
        if (read == 0) break;
        if (!detail::fitsDownload(done, read)) { ok = false; break; }
        DWORD written = 0;
        if (!::WriteFile(file, buffer, read, &written, nullptr) || written != read) {
            ok = false;
            break;
        }
        done += read;
        if (progress && !progress(done, total)) {
            ok = false;
            break;
        }
    }
    ::CloseHandle(file);
    if (!ok) {
        fs::remove(dest, ec);
        if (error && error->empty()) *error = "transfer aborted";
    }
    return ok;
}

} // namespace ot::core
