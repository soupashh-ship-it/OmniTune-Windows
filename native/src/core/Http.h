// WinHTTP transport + SSRF filter. PublicHostGuard is a 1:1 port of v0.2.1's (scheme allow-list, loopback and
// private/reserved IPv4 + IPv6 rejection, DNS resolution of names before the request is made).
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::core {

namespace fs = std::filesystem;

struct UrlCheck {
    bool allowed = false;
    std::string reason;
};

class PublicHostGuard {
public:
    static bool isPrivateOrReservedIp(uint32_t ipv4HostOrder);
    static bool isPrivateOrReservedV6Bytes(const uint8_t bytes[16]);
    static UrlCheck validateUrl(std::string_view url);   // sync; resolves the host
    // Validates and resolves once, returning a numeric IP string to pin WINHTTP_OPTION_RESOLUTION_HOSTNAME.
    static UrlCheck validateAndResolve(std::string_view url, std::wstring& pinnedAddressOut);
    static bool isAllowedScheme(std::string_view scheme);
};

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string error;      // transport error (empty on success)
    std::string finalUrl;   // effective URL after validated redirects
    std::string contentType;
    std::string etag;
    std::string retryAfter;
    int rateLimitRemaining = -1;
    int rateLimitResetIn = -1;
    int64_t bytes = 0;
    bool ok() const { return status >= 200 && status < 300; }
};

struct HttpStreamInfo {
    int status = 0;
    std::string finalUrl;
    std::string contentType;
    std::string contentRange;
    int icyMetaInterval = 0;
    int64_t contentLength = -1;
    int64_t contentRangeTotal = -1;
};

class HttpClient {
public:
    static HttpClient& get();

    HttpResponse get(std::string_view url,
                     const std::vector<std::pair<std::string, std::string>>& headers = {});

    HttpResponse request(std::string_view method, std::string_view url,
                         const std::vector<std::pair<std::string, std::string>>& headers = {},
                         std::string_view body = {});

    // Reads a public HTTP(S) response incrementally. Each redirect is checked before its connection is opened.
    bool stream(std::string_view url, const std::vector<std::pair<std::string, std::string>>& headers,
                const std::function<bool(const HttpStreamInfo&)>& onHeaders,
                const std::function<bool(std::span<const uint8_t>)>& onChunk,
                const std::function<bool()>& shouldStop, std::string* error = nullptr);

    // Streams the response body to disk; progress(done, total) may return false to abort.
    // Sends a browser User-Agent and a bytes=0- Range (googlevideo refuses bare requests).
    bool download(std::string_view url, const fs::path& dest,
                  const std::function<bool(int64_t done, int64_t total)>& progress = {},
                  std::string* error = nullptr);

    // Call after proxy settings change (v0.2.1 HttpHelper.RebuildClient).
    void rebuild();

    // Proxy actually in use, for diagnostics: "system", "off", "http://host:port", "socks5://host:port".
    std::string proxyDescription() const;
    uint64_t proxyGeneration() const { return _proxyGeneration.load(std::memory_order_acquire); }
    void* openWinHttpSession(const wchar_t* userAgent, unsigned long flags, uint64_t* generationOut = nullptr) const;
    bool hasExplicitProxy() const;
    void applyProxyCredentials(void* request) const;
    static std::wstring proxyBypassList(bool bypassLocal);
    static std::wstring buildRequestHeaders(
        std::span<const std::pair<std::string_view, std::string_view>> defaults,
        const std::vector<std::pair<std::string, std::string>>& overrides);

private:
    HttpClient() = default;
    mutable std::mutex _mutex;
    std::string _proxyDescription = "system";
    std::atomic<uint64_t> _proxyGeneration{1};
};

} // namespace ot::core
