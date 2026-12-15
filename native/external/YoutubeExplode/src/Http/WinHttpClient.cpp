// WinHTTP transport (default on Windows). All Windows-specific code lives in this file.
#if defined(YTE_HTTP_WINHTTP)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <YoutubeExplode/Exceptions.hpp>
#include <YoutubeExplode/Http/HttpClient.hpp>

#include "../Utils/StringUtils.hpp"

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "winhttp.lib")
#endif

// Constants that older SDK headers may not define.
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_OPTION_DECOMPRESSION
#define WINHTTP_OPTION_DECOMPRESSION 118
#endif
#ifndef WINHTTP_DECOMPRESSION_FLAG_ALL
#define WINHTTP_DECOMPRESSION_FLAG_ALL 0x00000003
#endif
#ifndef WINHTTP_PROTOCOL_FLAG_HTTP2
#define WINHTTP_PROTOCOL_FLAG_HTTP2 0x1
#endif
#ifndef WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL
#define WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL 133
#endif

namespace YoutubeExplode::Http::detail {

namespace {

std::wstring toWide(const std::string& s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string toUtf8(const wchar_t* s, std::size_t length) {
    if (length == 0)
        return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
    std::string r(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, static_cast<int>(length), &r[0], n, nullptr, nullptr);
    return r;
}

struct HandleCloser {
    void operator()(HINTERNET h) const noexcept {
        if (h)
            WinHttpCloseHandle(h);
    }
};
using Handle = std::unique_ptr<void, HandleCloser>;

[[noreturn]] void throwLastError(const std::string& what, const std::string& url) {
    const DWORD error = GetLastError();
    throw Exceptions::HttpRequestException("HTTP request to '" + url + "' failed: " + what +
                                           " (WinHTTP error " + std::to_string(error) + ").");
}

class WinHttpClient final : public IHttpClient {
public:
    explicit WinHttpClient(HttpClientOptions options) : options_(std::move(options)) {
        const wchar_t* agent = L"YoutubeExplode-cpp";
        if (options_.proxy == "direct") {
            session_.reset(WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        } else if (!options_.proxy.empty()) {
            auto proxy = toWide(options_.proxy);
            session_.reset(WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0));
        } else {
            // Automatic proxy (Windows 8.1+) honors system/WPAD settings; fall back for older systems.
            session_.reset(WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0));
            if (!session_)
                session_.reset(WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                           WINHTTP_NO_PROXY_BYPASS, 0));
        }
        if (!session_)
            throwLastError("WinHttpOpen", "");

        DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(session_.get(), WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof decompression);
        DWORD http2 = WINHTTP_PROTOCOL_FLAG_HTTP2;
        WinHttpSetOption(session_.get(), WINHTTP_OPTION_ENABLE_HTTP_PROTOCOL, &http2, sizeof http2);

        const int timeout = static_cast<int>(options_.timeout.count());
        WinHttpSetTimeouts(session_.get(), timeout, timeout, timeout, timeout);
    }

    HttpResponse send(const HttpRequest& request, const CancellationToken& cancellationToken) override {
        return perform(request, cancellationToken);
    }

private:
    static bool hasControlChars(const std::string& s) {
        for (unsigned char c : s) {
            if (c == '\r' || c == '\n' || c == '\0')
                return true;
        }
        return false;
    }

    static bool isRedirectStatus(DWORD status) {
        return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    }

    static std::string originKey(bool secure, const std::wstring& host, INTERNET_PORT port) {
        std::string out = secure ? "https://" : "http://";
        std::string h = toUtf8(host.data(), host.size());
        for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        out += h + ":" + std::to_string(port);
        return out;
    }

    HttpResponse perform(const HttpRequest& request, const CancellationToken& cancellationToken) {
        cancellationToken.throwIfCancellationRequested();

        std::string currentUrl = request.url;
        std::string currentMethod = request.method;
        std::string currentBody = request.body;
        Http::Headers currentHeaders = request.headers;
        std::string initialOrigin;

        for (int hop = 0; hop <= 5; ++hop) {
            cancellationToken.throwIfCancellationRequested();
            const std::wstring wideUrl = toWide(currentUrl);
            URL_COMPONENTS parts{};
            parts.dwStructSize = sizeof parts;
            parts.dwHostNameLength = static_cast<DWORD>(-1);
            parts.dwUrlPathLength = static_cast<DWORD>(-1);
            parts.dwExtraInfoLength = static_cast<DWORD>(-1);
            parts.dwSchemeLength = static_cast<DWORD>(-1);
            if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &parts))
                throwLastError("invalid URL", currentUrl);

            const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
            std::wstring pathAndQuery(parts.lpszUrlPath, parts.dwUrlPathLength);
            if (parts.lpszExtraInfo)
                pathAndQuery.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
            if (pathAndQuery.empty())
                pathAndQuery = L"/";
            const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
            if (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)
                throw Exceptions::HttpRequestException("Unsupported URL scheme in '" + currentUrl + "'.");
            const std::string origin = originKey(secure, host, parts.nPort);
            if (hop == 0) {
                initialOrigin = origin;
            } else if (origin != initialOrigin) {
                currentHeaders.erase(
                    std::remove_if(currentHeaders.begin(), currentHeaders.end(), [](const auto& kv) {
                        return YoutubeExplode::detail::iequals(kv.first, "cookie") ||
                               YoutubeExplode::detail::iequals(kv.first, "authorization") ||
                               YoutubeExplode::detail::iequals(kv.first, "proxy-authorization");
                    }),
                    currentHeaders.end());
            }

            Handle connection(WinHttpConnect(session_.get(), host.c_str(), parts.nPort, 0));
            if (!connection)
                throwLastError("WinHttpConnect", currentUrl);

            const std::wstring method = toWide(currentMethod);
            Handle req(WinHttpOpenRequest(connection.get(), method.c_str(), pathAndQuery.c_str(), nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          secure ? WINHTTP_FLAG_SECURE : 0));
            if (!req)
                throwLastError("WinHttpOpenRequest", currentUrl);

            // Cookies and redirects are managed explicitly to prevent cross-origin credential forwarding.
            DWORD disable = WINHTTP_DISABLE_COOKIES;
            WinHttpSetOption(req.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable);
            DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
            WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof redirectPolicy);

            std::wstring headerBlock;
            for (const auto& [name, value] : currentHeaders) {
                if (name.empty() || hasControlChars(name) || hasControlChars(value)) continue;
                headerBlock += toWide(name) + L": " + toWide(value) + L"\r\n";
            }

            const BOOL sent = WinHttpSendRequest(
                req.get(), headerBlock.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerBlock.c_str(),
                headerBlock.empty() ? 0 : static_cast<DWORD>(-1L),
                currentBody.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(currentBody.data()),
                static_cast<DWORD>(currentBody.size()), static_cast<DWORD>(currentBody.size()), 0);
            if (!sent)
                throwLastError("WinHttpSendRequest", currentUrl);
            if (!WinHttpReceiveResponse(req.get(), nullptr))
                throwLastError("WinHttpReceiveResponse", currentUrl);

            DWORD status = 0;
            DWORD statusSize = sizeof status;
            WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);

            if (isRedirectStatus(status) && hop < 5) {
                DWORD locBytes = 0;
                WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                    WINHTTP_NO_OUTPUT_BUFFER, &locBytes, WINHTTP_NO_HEADER_INDEX);
                if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && locBytes >= sizeof(wchar_t)) {
                    std::wstring locW(locBytes / sizeof(wchar_t), L'\0');
                    if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                                            locW.data(), &locBytes, WINHTTP_NO_HEADER_INDEX)) {
                        while (!locW.empty() && locW.back() == L'\0') locW.pop_back();
                        std::string loc = toUtf8(locW.data(), locW.size());
                        if (!loc.empty()) {
                            if (loc.rfind("//", 0) == 0) {
                                loc = (secure ? "https:" : "http:") + loc;
                            } else if (loc.find("://") == std::string::npos) {
                                loc = origin + (loc.front() == '/' ? loc : "/" + loc);
                            }
                            if (status == 301 || status == 302 || status == 303) {
                                currentMethod = "GET";
                                currentBody.clear();
                            }
                            currentUrl = std::move(loc);
                            continue;
                        }
                    }
                }
            }

            HttpResponse response;
            response.statusCode = static_cast<int>(status);

            DWORD headersSize = 0;
            WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                WINHTTP_NO_OUTPUT_BUFFER, &headersSize, WINHTTP_NO_HEADER_INDEX);
            if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && headersSize > 0) {
                std::vector<wchar_t> buffer(headersSize / sizeof(wchar_t) + 1);
                if (WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                        buffer.data(), &headersSize, WINHTTP_NO_HEADER_INDEX)) {
                    const auto raw = toUtf8(buffer.data(), headersSize / sizeof(wchar_t));
                    for (const auto& line : YoutubeExplode::detail::split(raw, '\n')) {
                        auto colon = line.find(':');
                        if (colon == std::string::npos || YoutubeExplode::detail::startsWith(line, "HTTP/"))
                            continue;
                        response.headers.emplace_back(YoutubeExplode::detail::trim(line.substr(0, colon)),
                                                      YoutubeExplode::detail::trim(line.substr(colon + 1)));
                    }
                }
            }

            std::vector<char> buffer(64 * 1024);
            while (true) {
                if (cancellationToken.isCancellationRequested())
                    throw Exceptions::OperationCanceledException();
                DWORD read = 0;
                if (!WinHttpReadData(req.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read))
                    throwLastError("WinHttpReadData", currentUrl);
                if (read == 0)
                    break;
                response.body.append(buffer.data(), read);
            }
            return response;
        }
        throw Exceptions::HttpRequestException("Too many HTTP redirects for '" + request.url + "'.");
    }

    HttpClientOptions options_;
    Handle session_;
};

} // namespace

std::shared_ptr<IHttpClient> createPlatformHttpClient(const HttpClientOptions& options) {
    return std::make_shared<WinHttpClient>(options);
}

} // namespace YoutubeExplode::Http::detail

#endif // YTE_HTTP_WINHTTP
