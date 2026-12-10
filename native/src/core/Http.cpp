#include "core/Http.h"

#include "core/Log.h"
#include "core/Secret.h"
#include "core/Settings.h"
#include "core/Util.h"

#include <windows.h>
#include <winhttp.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cctype>
#include <cwctype>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ws2_32.lib")

namespace ot::core {

namespace {

struct ParsedUrl {
    std::wstring scheme;
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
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
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &components)) return out;

    out.scheme.assign(components.lpszScheme, components.dwSchemeLength);
    out.host.assign(components.lpszHostName, components.dwHostNameLength);
    out.path.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.dwExtraInfoLength > 0) out.path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    out.port = components.nPort;
    out.valid = !out.host.empty();
    return out;
}

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    ~WinHttpHandle() {
        if (handle) ::WinHttpCloseHandle(handle);
    }
};

struct ProxyConfig {
    bool useSystem = true;
    bool enabled = false;
    std::wstring server;      // "http://host:port" or "socks5://host:port"
    std::wstring user;
    std::wstring password;
    std::wstring description = L"system";
};

ProxyConfig readProxyConfig() {
    ProxyConfig config;
    const Settings& settings = Settings::get();
    const std::string mode = settings.proxyMode();

    if (mode == "off") {
        config.useSystem = false;
        config.enabled = false;
        config.description = L"off";
        return config;
    }
    if (mode != "http" && mode != "socks5") {
        config.description = L"system";
        return config;
    }

    const std::string host = settings.text("proxyHost");
    const int port = settings.integer("proxyPort");
    if (host.empty() || port <= 0) {
        config.description = L"system";
        return config;
    }

    config.useSystem = false;
    config.enabled = true;
    const std::wstring scheme = mode == "socks5" ? L"socks5" : L"http";
    config.server = scheme + L"://" + toWide(host) + L":" + std::to_wstring(port);
    config.user = toWide(settings.text("proxyUser"));
    if (!config.user.empty()) {
        if (const auto secret = Secret::read(AppPaths::get().proxySecrets)) config.password = toWide(*secret);
    }
    config.description = config.server;
    return config;
}

} // namespace

// ---- PublicHostGuard -------------------------------------------------------------------------------

bool PublicHostGuard::isAllowedScheme(std::string_view scheme) {
    std::string lowered(scheme);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered == "http" || lowered == "https";
}

bool PublicHostGuard::isPrivateOrReservedIp(uint32_t ip) {
    const auto inRange = [ip](uint32_t base, uint32_t mask) { return (ip & mask) == base; };
    if (inRange(0x00000000u, 0xFF000000u)) return true;   // 0.0.0.0/8
    if (inRange(0x0A000000u, 0xFF000000u)) return true;   // 10/8
    if (inRange(0x7F000000u, 0xFF000000u)) return true;   // loopback
    if (inRange(0xA9FE0000u, 0xFFFF0000u)) return true;   // link-local
    if (inRange(0xAC100000u, 0xFFF00000u)) return true;   // 172.16/12
    if (inRange(0xC0A80000u, 0xFFFF0000u)) return true;   // 192.168/16
    if (inRange(0x64400000u, 0xFFC00000u)) return true;   // 100.64/10 carrier NAT
    if (inRange(0xE0000000u, 0xF0000000u)) return true;   // multicast
    if (inRange(0xF0000000u, 0xF0000000u)) return true;   // reserved
    if (ip == 0xFFFFFFFFu) return true;                   // broadcast
    return false;
}

UrlCheck PublicHostGuard::validateUrl(std::string_view url) {
    const ParsedUrl parsed = parseUrl(url);
    if (!parsed.valid) return {false, "invalid url"};

    const std::string scheme = toUtf8(parsed.scheme);
    if (!isAllowedScheme(scheme)) return {false, "scheme not allowed"};

    std::wstring host = lower(parsed.host);
    if (host.size() >= 2 && host.front() == L'[' && host.back() == L']') host = host.substr(1, host.size() - 2);

    if (host == L"localhost" || (host.size() > 9 && host.compare(host.size() - 9, 9, L".localhost") == 0))
        return {false, "localhost is not allowed"};

    // Literal IPv4?
    IN_ADDR v4{};
    if (::InetPtonW(AF_INET, host.c_str(), &v4) == 1) {
        const uint32_t ip = ntohl(v4.S_un.S_addr);
        if (isPrivateOrReservedIp(ip)) return {false, "private or reserved address"};
        return {true, {}};
    }

    // Literal IPv6?
    IN6_ADDR v6{};
    if (::InetPtonW(AF_INET6, host.c_str(), &v6) == 1) {
        const bool loopback = IN6_IS_ADDR_LOOPBACK(&v6);
        const bool linkLocal = IN6_IS_ADDR_LINKLOCAL(&v6);
        const bool siteLocal = IN6_IS_ADDR_SITELOCAL(&v6);
        const bool uniqueLocal = (v6.u.Byte[0] & 0xFE) == 0xFC;
        if (loopback || linkLocal || siteLocal || uniqueLocal) return {false, "private or reserved address"};
        return {true, {}};
    }

    // Name: resolve, then reject if ANY answer is private (DNS rebinding guard).
    ADDRINFOW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    ADDRINFOW* result = nullptr;
    const std::wstring port = std::to_wstring(parsed.port ? parsed.port : (parsed.scheme == L"https" ? 443 : 80));
    if (::GetAddrInfoW(host.c_str(), port.c_str(), &hints, &result) != 0 || !result)
        return {false, "host could not be resolved"};

    UrlCheck check{true, {}};
    for (ADDRINFOW* entry = result; entry; entry = entry->ai_next) {
        if (entry->ai_family == AF_INET) {
            const auto* sa = reinterpret_cast<const sockaddr_in*>(entry->ai_addr);
            if (isPrivateOrReservedIp(ntohl(sa->sin_addr.S_un.S_addr))) {
                check = {false, "host resolves to a private address"};
                break;
            }
        } else if (entry->ai_family == AF_INET6) {
            const auto* sa = reinterpret_cast<const sockaddr_in6*>(entry->ai_addr);
            if (IN6_IS_ADDR_LOOPBACK(&sa->sin6_addr) || IN6_IS_ADDR_LINKLOCAL(&sa->sin6_addr) ||
                IN6_IS_ADDR_SITELOCAL(&sa->sin6_addr) || (sa->sin6_addr.u.Byte[0] & 0xFE) == 0xFC) {
                check = {false, "host resolves to a private address"};
                break;
            }
        }
    }
    ::FreeAddrInfoW(result);
    return check;
}

// ---- HttpClient ------------------------------------------------------------------------------------

HttpClient& HttpClient::get() {
    static HttpClient instance;
    static bool initialised = false;
    if (!initialised) {
        initialised = true;
        WSADATA data{};
        ::WSAStartup(MAKEWORD(2, 2), &data);
        instance.rebuild();
    }
    return instance;
}

void HttpClient::rebuild() { _proxyDescription = toUtf8(readProxyConfig().description); }

std::string HttpClient::proxyDescription() const { return _proxyDescription; }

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
    HttpResponse response;
    const UrlCheck guard = PublicHostGuard::validateUrl(url);
    if (!guard.allowed) {
        response.error = "blocked by PublicHostGuard: " + guard.reason;
        return response;
    }

    const ProxyConfig proxy = readProxyConfig();
    WinHttpHandle session{::WinHttpOpen(L"OmniTune/0.2.1", proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
                                                                          : WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) {
        response.error = "WinHttpOpen failed";
        return response;
    }
    ::WinHttpSetTimeouts(session.handle, 15000, 15000, 30000, 30000);

    if (proxy.enabled) {
        WINHTTP_PROXY_INFO info{};
        info.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        info.lpszProxy = const_cast<wchar_t*>(proxy.server.c_str());
        ::WinHttpSetOption(session.handle, WINHTTP_OPTION_PROXY, &info, sizeof info);
        if (!proxy.user.empty())
            ::WinHttpSetOption(session.handle, WINHTTP_OPTION_PROXY_USERNAME,
                               const_cast<wchar_t*>(proxy.user.c_str()),
                               static_cast<DWORD>(proxy.user.size() * sizeof(wchar_t)));
        if (!proxy.password.empty())
            ::WinHttpSetOption(session.handle, WINHTTP_OPTION_PROXY_PASSWORD,
                               const_cast<wchar_t*>(proxy.password.c_str()),
                               static_cast<DWORD>(proxy.password.size() * sizeof(wchar_t)));
    }

    const ParsedUrl parsed = parseUrl(url);
    WinHttpHandle connection{::WinHttpConnect(session.handle, parsed.host.c_str(), parsed.port, 0)};
    if (!connection.handle) {
        response.error = "WinHttpConnect failed";
        return response;
    }

    const wchar_t* acceptTypes[] = {L"*/*", nullptr};
    WinHttpHandle request{::WinHttpOpenRequest(connection.handle, L"GET", parsed.path.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, acceptTypes,
                                               parsed.scheme == L"https" ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.handle) {
        response.error = "WinHttpOpenRequest failed";
        return response;
    }

    std::wstring headerBlock;
    headerBlock += L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                   L"OmniTune/0.2.1 Chrome/131.0.0.0 Safari/537.36\r\n";
    headerBlock += L"Accept-Language: en-US,en;q=0.9\r\n";
    for (const auto& [name, value] : headers) headerBlock += toWide(name + ": " + value) + L"\r\n";

    if (!::WinHttpSendRequest(request.handle, headerBlock.c_str(), static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0,
                              0, 0) ||
        !::WinHttpReceiveResponse(request.handle, nullptr)) {
        response.error = "request failed (error " + std::to_string(::GetLastError()) + ")";
        return response;
    }

    DWORD status = 0;
    DWORD size = sizeof status;
    ::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    response.status = static_cast<int>(status);
    response.body = readAll(request.handle, 32ll << 20, nullptr);
    response.bytes = static_cast<int64_t>(response.body.size());
    return response;
}

bool HttpClient::download(std::string_view url, const fs::path& dest,
                          const std::function<bool(int64_t, int64_t)>& progress, std::string* error) {
    const auto fail = [error](const std::string& message) {
        if (error) *error = message;
        Log::warn("Http", "download failed: " + message);
        return false;
    };

    const UrlCheck guard = PublicHostGuard::validateUrl(url);
    if (!guard.allowed) return fail("blocked by PublicHostGuard: " + guard.reason);

    const ProxyConfig proxy = readProxyConfig();
    WinHttpHandle session{::WinHttpOpen(L"OmniTune/0.2.1", proxy.useSystem ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
                                                                          : WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.handle) return false;

    const ParsedUrl parsed = parseUrl(url);
    WinHttpHandle connection{::WinHttpConnect(session.handle, parsed.host.c_str(), parsed.port, 0)};
    if (!connection.handle) return false;

    WinHttpHandle request{::WinHttpOpenRequest(connection.handle, L"GET", parsed.path.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               parsed.scheme == L"https" ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.handle) return fail("WinHttpOpenRequest failed");

    // googlevideo rejects requests without a browser identity, and honours Range for progressive reads
    // (v0.2.1's MediaStream fetches ~10 MB ranges for the same reason).
    std::wstring headers =
        L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        L"OmniTune/0.2.1 Chrome/131.0.0.0 Safari/537.36\r\n"
        L"Accept: */*\r\n"
        L"Accept-Language: en-US,en;q=0.9\r\n"
        L"Range: bytes=0-\r\n";
    if (!::WinHttpSendRequest(request.handle, headers.c_str(), static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !::WinHttpReceiveResponse(request.handle, nullptr))
        return fail("request failed (error " + std::to_string(::GetLastError()) + ")");

    DWORD status = 0;
    DWORD statusSize = sizeof status;
    ::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 200 && status != 206)
        return fail("HTTP " + std::to_string(status) + " from the media host");

    wchar_t lengthText[32]{};
    DWORD lengthSize = sizeof lengthText;
    int64_t total = -1;
    if (::WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText,
                              &lengthSize, WINHTTP_NO_HEADER_INDEX))
        total = _wtoi64(lengthText);

    std::error_code ec;
    if (dest.has_parent_path()) fs::create_directories(dest.parent_path(), ec);
    HANDLE file = ::CreateFileW(dest.wstring().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return fail("could not create the destination file");

    int64_t done = 0;
    bool ok = true;
    char buffer[65536];
    for (;;) {
        DWORD read = 0;
        if (!::WinHttpReadData(request.handle, buffer, sizeof buffer, &read)) {
            ok = false;
            break;
        }
        if (read == 0) break;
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
