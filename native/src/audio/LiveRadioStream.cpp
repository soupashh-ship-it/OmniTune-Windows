#include "audio/LiveRadioStream.h"

#include "core/Http.h"
#include "core/Util.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace ot::audio::radio {
namespace {

std::string trim(std::string_view value) {
    size_t begin = 0;
    size_t end = value.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return std::string(value.substr(begin, end - begin));
}

std::string lower(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool startsWithI(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() && lower(value.substr(0, prefix.size())) == lower(prefix);
}

bool endsWithI(std::string_view value, std::string_view suffix) {
    return value.size() >= suffix.size() && lower(value.substr(value.size() - suffix.size())) == lower(suffix);
}

std::optional<int64_t> parseInteger(std::string_view value) {
    int64_t result = 0;
    const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (ec != std::errc{} || ptr != value.data() + value.size()) return std::nullopt;
    return result;
}

std::optional<double> parseDouble(std::string_view value) {
    std::string copy(value);
    char* end = nullptr;
    const double result = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(result)) return std::nullopt;
    return result;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::optional<std::array<uint8_t, 16>> parseIv(std::string_view value) {
    if (value.size() != 34 || value[0] != '0' || (value[1] != 'x' && value[1] != 'X')) return std::nullopt;
    std::array<uint8_t, 16> iv{};
    for (size_t i = 0; i < iv.size(); ++i) {
        const int hi = hexNibble(value[2 + i * 2]);
        const int lo = hexNibble(value[3 + i * 2]);
        if (hi < 0 || lo < 0) return std::nullopt;
        iv[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return iv;
}

std::optional<std::string> attribute(std::string_view line, std::string_view key) {
    const std::string lowered = lower(line);
    const std::string needle = lower(key) + "=";
    size_t pos = 0;
    while ((pos = lowered.find(needle, pos)) != std::string::npos) {
        if (pos > 0 && lowered[pos - 1] != ':' && lowered[pos - 1] != ',') {
            pos += needle.size();
            continue;
        }
        size_t valueStart = pos + needle.size();
        if (valueStart >= line.size()) return std::string{};
        if (line[valueStart] == '"') {
            const size_t end = line.find('"', valueStart + 1);
            if (end == std::string_view::npos) return std::nullopt;
            return std::string(line.substr(valueStart + 1, end - valueStart - 1));
        }
        size_t end = line.find(',', valueStart);
        if (end == std::string_view::npos) end = line.size();
        return trim(line.substr(valueStart, end - valueStart));
    }
    return std::nullopt;
}

std::string utf8FromCodePage(std::span<const uint8_t> input, UINT codePage) {
    if (input.empty()) return {};
    const int wideLength = ::MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0,
                                                  reinterpret_cast<const char*>(input.data()),
                                                  static_cast<int>(input.size()), nullptr, 0);
    if (wideLength <= 0) return {};
    std::wstring wide(static_cast<size_t>(wideLength), L'\0');
    if (::MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0,
                              reinterpret_cast<const char*>(input.data()), static_cast<int>(input.size()),
                              wide.data(), wideLength) <= 0)
        return {};
    const int utf8Length = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, nullptr, 0, nullptr, nullptr);
    if (utf8Length <= 0) return {};
    std::string utf8(static_cast<size_t>(utf8Length), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideLength, utf8.data(), utf8Length, nullptr, nullptr);
    return utf8;
}

std::array<uint8_t, 16> sequenceIv(int64_t sequence) {
    std::array<uint8_t, 16> iv{};
    const uint64_t value = static_cast<uint64_t>(std::max<int64_t>(0, sequence));
    for (size_t i = 0; i < 8; ++i) iv[15 - i] = static_cast<uint8_t>(value >> (i * 8));
    return iv;
}

bool isPrivateAddress(const sockaddr* address) {
    if (!address) return true;
    if (address->sa_family == AF_INET) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(address);
        return ot::core::PublicHostGuard::isPrivateOrReservedIp(ntohl(v4->sin_addr.s_addr));
    }
    if (address->sa_family == AF_INET6) {
        const auto* v6 = reinterpret_cast<const sockaddr_in6*>(address);
        if (IN6_IS_ADDR_V4MAPPED(&v6->sin6_addr)) {
            uint32_t mapped = 0;
            std::memcpy(&mapped, &v6->sin6_addr.u.Byte[12], sizeof(mapped));
            return ot::core::PublicHostGuard::isPrivateOrReservedIp(ntohl(mapped));
        }
        return IN6_IS_ADDR_UNSPECIFIED(&v6->sin6_addr) || IN6_IS_ADDR_LOOPBACK(&v6->sin6_addr) ||
               IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr) || IN6_IS_ADDR_SITELOCAL(&v6->sin6_addr) ||
               IN6_IS_ADDR_MULTICAST(&v6->sin6_addr) || (v6->sin6_addr.u.Byte[0] & 0xFE) == 0xFC;
    }
    return true;
}

struct RawTarget {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool isIpv6 = false;
};

bool parseRawTarget(std::string_view url, RawTarget& target, std::string& error) {
    const std::wstring wide = ot::core::toWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
        error = "invalid Shoutcast URL";
        return false;
    }
    const std::wstring scheme(parts.lpszScheme, parts.dwSchemeLength);
    if (scheme != L"http") {
        error = "raw Shoutcast fallback only supports HTTP; use WinHTTP for HTTPS";
        return false;
    }
    if (parts.dwUserNameLength || parts.dwPasswordLength) {
        error = "credentials in station URLs are blocked";
        return false;
    }
    target.host.assign(parts.lpszHostName, parts.dwHostNameLength);
    target.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) target.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (target.path.empty()) target.path = L"/";
    target.port = parts.nPort;
    target.isIpv6 = target.host.find(L':') != std::wstring::npos;
    return !target.host.empty();
}

class SocketHandle {
public:
    explicit SocketHandle(SOCKET value = INVALID_SOCKET) : value_(value) {}
    ~SocketHandle() { if (value_ != INVALID_SOCKET) ::closesocket(value_); }
    SocketHandle(const SocketHandle&) = delete;
    SocketHandle& operator=(const SocketHandle&) = delete;
    SocketHandle(SocketHandle&& other) noexcept : value_(std::exchange(other.value_, INVALID_SOCKET)) {}
    SocketHandle& operator=(SocketHandle&& other) noexcept {
        if (this != &other) {
            if (value_ != INVALID_SOCKET) ::closesocket(value_);
            value_ = std::exchange(other.value_, INVALID_SOCKET);
        }
        return *this;
    }
    SOCKET get() const { return value_; }
    explicit operator bool() const { return value_ != INVALID_SOCKET; }
private:
    SOCKET value_;
};

bool rawShoutcastOnce(std::string_view url, const std::atomic<bool>& stop,
                      const IcyDemuxer::AudioCallback& audio, const IcyDemuxer::TitleCallback& title,
                      std::string& redirect, std::string& error) {
    RawTarget target;
    if (!parseRawTarget(url, target, error)) return false;
    const std::wstring port = std::to_wstring(target.port);
    ADDRINFOW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    ADDRINFOW* addresses = nullptr;
    const int resolve = ::GetAddrInfoW(target.host.c_str(), port.c_str(), &hints, &addresses);
    if (resolve != 0 || !addresses) {
        error = "Shoutcast host could not be resolved";
        return false;
    }
    bool privateAddress = false;
    for (auto* current = addresses; current; current = current->ai_next)
        privateAddress |= isPrivateAddress(current->ai_addr);
    if (privateAddress) {
        ::FreeAddrInfoW(addresses);
        error = "Shoutcast host resolves to a private or reserved address";
        return false;
    }

    SocketHandle socket;
    for (auto* current = addresses; current; current = current->ai_next) {
        SocketHandle candidate(::socket(current->ai_family, current->ai_socktype, current->ai_protocol));
        if (candidate && ::connect(candidate.get(), current->ai_addr, static_cast<int>(current->ai_addrlen)) == 0) {
            socket = std::move(candidate);
            break;
        }
    }
    ::FreeAddrInfoW(addresses);
    if (!socket) {
        error = "could not connect to the Shoutcast host";
        return false;
    }
    DWORD timeoutMs = 1500;
    ::setsockopt(socket.get(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    std::wstring hostHeader = target.isIpv6 ? L"[" + target.host + L"]" : target.host;
    if (target.port != INTERNET_DEFAULT_HTTP_PORT) hostHeader += L":" + std::to_wstring(target.port);
    const std::wstring requestWide = L"GET " + target.path + L" HTTP/1.0\r\nHost: " + hostHeader +
                                     L"\r\nIcy-MetaData: 1\r\nUser-Agent: WinampMPEG/5.0\r\nConnection: close\r\n\r\n";
    const std::string request = ot::core::toUtf8(requestWide);
    size_t sent = 0;
    while (sent < request.size()) {
        const int count = ::send(socket.get(), request.data() + sent, static_cast<int>(request.size() - sent), 0);
        if (count <= 0) {
            error = "failed to send the Shoutcast request";
            return false;
        }
        sent += static_cast<size_t>(count);
    }

    std::string header;
    header.reserve(2048);
    char ch = 0;
    while (header.size() < 16 * 1024 && header.find("\r\n\r\n") == std::string::npos) {
        if (stop.load(std::memory_order_relaxed)) return true;
        const int count = ::recv(socket.get(), &ch, 1, 0);
        if (count == 0) break;
        if (count < 0) {
            const int code = ::WSAGetLastError();
            if (code == WSAETIMEDOUT || code == WSAEWOULDBLOCK) continue;
            error = "failed while reading the Shoutcast response header";
            return false;
        }
        header.push_back(ch);
    }
    if (header.find("\r\n\r\n") == std::string::npos) {
        error = "Shoutcast response header is incomplete or too large";
        return false;
    }

    const size_t lineEnd = header.find("\r\n");
    const std::string statusLine = header.substr(0, lineEnd);
    if (statusLine.rfind("ICY 200", 0) != 0 && statusLine.find(" 200 ") == std::string::npos) {
        if (statusLine.find(" 301 ") != std::string::npos || statusLine.find(" 302 ") != std::string::npos ||
            statusLine.find(" 303 ") != std::string::npos || statusLine.find(" 307 ") != std::string::npos ||
            statusLine.find(" 308 ") != std::string::npos) {
            size_t line = lineEnd + 2;
            while (line < header.size()) {
                const size_t end = header.find("\r\n", line);
                if (end == std::string::npos || end == line) break;
                const std::string_view headerLine(header.data() + line, end - line);
                if (startsWithI(headerLine, "Location:")) {
                    redirect = trim(headerLine.substr(9));
                    return !redirect.empty();
                }
                line = end + 2;
            }
        }
        error = "Shoutcast server returned " + statusLine;
        return false;
    }

    int metaInt = 0;
    size_t line = lineEnd + 2;
    while (line < header.size()) {
        const size_t end = header.find("\r\n", line);
        if (end == std::string::npos || end == line) break;
        const std::string_view headerLine(header.data() + line, end - line);
        if (startsWithI(headerLine, "icy-metaint:")) {
            const auto value = parseInteger(trim(headerLine.substr(12)));
            if (value && *value > 0 && *value <= std::numeric_limits<int>::max()) metaInt = static_cast<int>(*value);
        }
        line = end + 2;
    }

    IcyDemuxer demux(metaInt, audio, title);
    std::array<uint8_t, 16 * 1024> buffer{};
    while (!stop.load(std::memory_order_relaxed)) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(socket.get(), &readSet);
        timeval timeout{1, 0};
        const int ready = ::select(0, &readSet, nullptr, nullptr, &timeout);
        if (ready == 0) continue;
        if (ready == SOCKET_ERROR) {
            error = "Shoutcast socket wait failed";
            return false;
        }
        const int count = ::recv(socket.get(), reinterpret_cast<char*>(buffer.data()), static_cast<int>(buffer.size()), 0);
        if (count == 0) return true;
        if (count < 0) {
            const int code = ::WSAGetLastError();
            if (code == WSAETIMEDOUT || code == WSAEWOULDBLOCK) continue;
            error = "Shoutcast stream read failed";
            return false;
        }
        demux.feed(std::span<const uint8_t>(buffer.data(), static_cast<size_t>(count)));
    }
    return true;
}

} // namespace

std::optional<std::string> resolveUrl(std::string_view baseUrl, std::string_view relativeOrAbsoluteUrl) {
    const std::string reference = trim(relativeOrAbsoluteUrl);
    if (reference.empty()) return std::nullopt;
    if (reference.starts_with("http://") || reference.starts_with("https://")) return reference;
    const std::wstring wideBase = ot::core::toWide(baseUrl);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wideBase.c_str(), static_cast<DWORD>(wideBase.size()), 0, &parts)) return std::nullopt;
    const std::wstring scheme(parts.lpszScheme, parts.dwSchemeLength);
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    if (host.find(L':') != std::wstring::npos && (host.empty() || host.front() != L'[')) host = L"[" + host + L"]";
    std::wstring origin = scheme + L"://" + host;
    const INTERNET_PORT defaultPort = scheme == L"https" ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
    if (parts.nPort != defaultPort) origin += L":" + std::to_wstring(parts.nPort);
    const std::wstring rel = ot::core::toWide(reference);
    if (rel.starts_with(L"//")) return ot::core::toUtf8(scheme + L":" + rel);
    if (rel.starts_with(L"/")) return ot::core::toUtf8(origin + rel);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (path.empty()) path = L"/";
    const size_t queryAt = path.find_first_of(L"?#");
    if (queryAt != std::wstring::npos) path.resize(queryAt);
    const size_t slash = path.find_last_of(L'/');
    path = (slash == std::wstring::npos ? L"/" : path.substr(0, slash + 1)) + rel;

    std::vector<std::wstring> components;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t end = path.find(L'/', pos);
        if (end == std::wstring::npos) end = path.size();
        const std::wstring part = path.substr(pos, end - pos);
        if (part == L"..") {
            if (!components.empty()) components.pop_back();
        } else if (!part.empty() && part != L".") {
            components.push_back(part);
        }
        pos = end + 1;
    }
    std::wstring normalized = L"/";
    for (size_t i = 0; i < components.size(); ++i) {
        if (i) normalized += L"/";
        normalized += components[i];
    }
    if (path.ends_with(L"/") && !normalized.ends_with(L"/")) normalized += L"/";
    const size_t fragment = normalized.find(L'#');
    if (fragment != std::wstring::npos) normalized.resize(fragment);
    return ot::core::toUtf8(origin + normalized);
}

bool validateStationUrl(std::string_view url, std::string* reason) {
    const std::wstring wide = ot::core::toWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!::WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
        if (reason) *reason = "invalid station URL";
        return false;
    }
    if (parts.dwUserNameLength || parts.dwPasswordLength) {
        if (reason) *reason = "credentials in station URLs are blocked";
        return false;
    }
    const std::string scheme = ot::core::toUtf8(std::wstring(parts.lpszScheme, parts.dwSchemeLength));
    if (!ot::core::PublicHostGuard::isAllowedScheme(scheme)) {
        if (reason) *reason = "station URL scheme is not HTTP(S)";
        return false;
    }
    const auto check = ot::core::PublicHostGuard::validateUrl(url);
    if (reason) *reason = check.reason;
    return check.allowed;
}

ParsedPlaylist parsePlaylist(std::string_view url, std::string_view contentType, std::string_view body) {
    ParsedPlaylist result;
    const std::string text = trim(body);
    const std::string loweredUrl = lower(url);
    const std::string loweredType = lower(contentType);
    const bool m3u = startsWithI(text, "#EXTM3U") || loweredUrl.find(".m3u") != std::string::npos ||
                     loweredType.find("mpegurl") != std::string::npos;

    if (m3u) {
        bool master = false;
        bool media = false;
        int64_t nextSequence = 0;
        double pendingDuration = 0;
        std::optional<std::string> keyUrl;
        std::optional<std::array<uint8_t, 16>> iv;
        std::optional<std::string> mapUrl;
        std::vector<std::pair<int64_t, std::string>> variants;
        int64_t pendingBandwidth = 0;

        size_t start = 0;
        while (start <= text.size()) {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            const std::string line = trim(std::string_view(text).substr(start, end - start));
            start = end + 1;
            if (line.empty()) continue;
            if (startsWithI(line, "#EXT-X-STREAM-INF:")) {
                master = true;
                const auto bandwidth = attribute(line, "BANDWIDTH");
                pendingBandwidth = bandwidth ? parseInteger(*bandwidth).value_or(0) : 0;
                continue;
            }
            if (startsWithI(line, "#EXT-X-TARGETDURATION:")) {
                media = true;
                result.targetDurationSeconds = static_cast<int>(std::clamp<int64_t>(
                    parseInteger(std::string_view(line).substr(22)).value_or(6), 1, 120));
                continue;
            }
            if (startsWithI(line, "#EXT-X-MEDIA-SEQUENCE:")) {
                media = true;
                result.mediaSequence = std::max<int64_t>(0, parseInteger(std::string_view(line).substr(22)).value_or(0));
                nextSequence = result.mediaSequence;
                continue;
            }
            if (startsWithI(line, "#EXTINF:")) {
                media = true;
                const size_t colon = line.find(':');
                const size_t comma = line.find(',', colon == std::string::npos ? 0 : colon + 1);
                pendingDuration = colon != std::string::npos
                                      ? parseDouble(std::string_view(line).substr(colon + 1,
                                            (comma == std::string::npos ? line.size() : comma) - colon - 1)).value_or(0)
                                      : 0;
                continue;
            }
            if (startsWithI(line, "#EXT-X-KEY:")) {
                media = true;
                const auto method = attribute(line, "METHOD");
                if (!method || lower(*method) == "none") {
                    keyUrl.reset();
                    iv.reset();
                } else if (lower(*method) == "aes-128") {
                    const auto uri = attribute(line, "URI");
                    keyUrl = uri ? resolveUrl(url, *uri) : std::nullopt;
                    const auto parsed = attribute(line, "IV");
                    iv = parsed ? parseIv(*parsed) : std::nullopt;
                } else {
                    keyUrl.reset();
                    iv.reset();
                }
                continue;
            }
            if (startsWithI(line, "#EXT-X-MAP:")) {
                media = true;
                const auto uri = attribute(line, "URI");
                mapUrl = uri ? resolveUrl(url, *uri) : std::nullopt;
                continue;
            }
            if (startsWithI(line, "#EXT-X-ENDLIST")) {
                media = true;
                result.endList = true;
                continue;
            }
            if (line.front() == '#') continue;

            const auto resolved = resolveUrl(url, line);
            if (!resolved) continue;
            if (master) {
                variants.emplace_back(pendingBandwidth, *resolved);
                pendingBandwidth = 0;
            } else {
                result.entries.push_back(*resolved);
                if (media) {
                    result.segments.push_back({*resolved, nextSequence++, pendingDuration, keyUrl, iv, mapUrl});
                    pendingDuration = 0;
                }
            }
        }
        if (master) {
            result.kind = PlaylistKind::HlsMaster;
            if (!variants.empty()) {
                const auto best = std::max_element(variants.begin(), variants.end(),
                    [](const auto& a, const auto& b) { return a.first < b.first; });
                result.entries.push_back(best->second);
            }
        } else if (media) {
            result.kind = PlaylistKind::HlsMedia;
        } else {
            result.kind = PlaylistKind::M3u;
        }
        return result;
    }

    if (startsWithI(text, "[playlist]") || loweredUrl.find(".pls") != std::string::npos ||
        loweredType.find("scpls") != std::string::npos) {
        result.kind = PlaylistKind::Pls;
        size_t start = 0;
        while (start <= text.size()) {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            const std::string line = trim(std::string_view(text).substr(start, end - start));
            start = end + 1;
            if (line.size() < 6 || !startsWithI(line, "File")) continue;
            const size_t equal = line.find('=');
            if (equal == std::string::npos || !parseInteger(std::string_view(line).substr(4, equal - 4))) continue;
            if (const auto resolved = resolveUrl(url, std::string_view(line).substr(equal + 1)))
                result.entries.push_back(*resolved);
        }
        return result;
    }

    if (startsWithI(text, "<asx") || loweredUrl.find(".asx") != std::string::npos ||
        loweredType.find("ms-asf") != std::string::npos) {
        result.kind = PlaylistKind::Asx;
        const std::string lowered = lower(text);
        size_t search = 0;
        while ((search = lowered.find("<ref", search)) != std::string::npos) {
            const size_t tagEnd = text.find('>', search);
            if (tagEnd == std::string::npos) break;
            const std::string tag = text.substr(search, tagEnd - search + 1);
            const std::string lowerTag = lower(tag);
            size_t href = lowerTag.find("href");
            if (href != std::string::npos) {
                const size_t equal = tag.find('=', href + 4);
                if (equal != std::string::npos) {
                    size_t valueStart = equal + 1;
                    while (valueStart < tag.size() && std::isspace(static_cast<unsigned char>(tag[valueStart]))) ++valueStart;
                    if (valueStart < tag.size() && (tag[valueStart] == '\"' || tag[valueStart] == '\'')) {
                        const char quote = tag[valueStart++];
                        const size_t valueEnd = tag.find(quote, valueStart);
                        if (valueEnd != std::string::npos) {
                            if (const auto resolved = resolveUrl(url, std::string_view(tag).substr(valueStart, valueEnd - valueStart)))
                                result.entries.push_back(*resolved);
                        }
                    }
                }
            }
            search = tagEnd + 1;
        }
        return result;
    }

    result.kind = PlaylistKind::DirectStream;
    result.entries.push_back(std::string(url));
    return result;
}

std::optional<ResolvedRadioTarget> resolveStationPlaylist(std::string_view url, const PlaylistFetch& fetch,
                                                           std::string* error) {
    const auto fail = [error](std::string message) -> std::optional<ResolvedRadioTarget> {
        if (error) *error = std::move(message);
        return std::nullopt;
    };
    if (!fetch) return fail("radio playlist resolution requires a fetch callback");

    std::string current(url);
    std::vector<std::string> visited;
    for (int depth = 0; depth < 6; ++depth) {
        std::string reason;
        if (!validateStationUrl(current, &reason)) return fail("SSRF guard blocked radio playlist URL: " + reason);
        std::string path = current.substr(0, current.find_first_of("?#"));
        const bool playlistUrl = endsWithI(path, ".pls") || endsWithI(path, ".m3u") ||
                                 endsWithI(path, ".m3u8") || endsWithI(path, ".asx");
        if (!playlistUrl) return ResolvedRadioTarget{current, false};
        const std::string identity = lower(current);
        if (std::find(visited.begin(), visited.end(), identity) != visited.end())
            return fail("radio playlist loop detected");
        visited.push_back(identity);

        std::string fetchError;
        auto document = fetch(current, fetchError);
        if (!document)
            return fail(fetchError.empty() ? "radio playlist request failed" : std::move(fetchError));
        const std::string effectiveUrl = document->effectiveUrl.empty() ? current : document->effectiveUrl;
        if (!validateStationUrl(effectiveUrl, &reason))
            return fail("SSRF guard blocked radio playlist redirect: " + reason);
        const ParsedPlaylist parsed = parsePlaylist(effectiveUrl, document->contentType, document->body);
        if (parsed.kind == PlaylistKind::HlsMaster || parsed.kind == PlaylistKind::HlsMedia)
            return ResolvedRadioTarget{effectiveUrl, true};
        if (parsed.kind == PlaylistKind::Pls || parsed.kind == PlaylistKind::M3u || parsed.kind == PlaylistKind::Asx) {
            if (parsed.entries.empty()) return fail("radio playlist did not contain a playable URL");
            current = parsed.entries.front();
            continue;
        }
        return fail("radio URL did not contain a supported playlist");
    }
    return fail("radio playlist nesting exceeded six levels");
}

std::optional<std::vector<uint8_t>> decryptAes128Cbc(
    std::span<const uint8_t> cipher, const std::array<uint8_t, 16>& key,
    const std::array<uint8_t, 16>& iv, std::string* error) {
    const auto fail = [error](std::string message) -> std::optional<std::vector<uint8_t>> {
        if (error) *error = std::move(message);
        return std::nullopt;
    };
    if (cipher.empty() || cipher.size() % 16 != 0 || cipher.size() > ULONG_MAX)
        return fail("HLS AES-128 ciphertext must be a nonempty sequence of 16-byte blocks");

    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE keyHandle = nullptr;
    std::vector<uint8_t> object;
    std::vector<uint8_t> output(cipher.size());
    const NTSTATUS openStatus = ::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (openStatus < 0) return fail("Windows CNG could not open AES");
    const NTSTATUS modeStatus = ::BCryptSetProperty(algorithm, BCRYPT_CHAINING_MODE,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_CBC)),
        static_cast<ULONG>((wcslen(BCRYPT_CHAIN_MODE_CBC) + 1) * sizeof(wchar_t)), 0);
    ULONG objectLength = 0;
    ULONG returned = 0;
    NTSTATUS status = modeStatus;
    if (status >= 0) status = ::BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectLength), sizeof(objectLength), &returned, 0);
    if (status >= 0) {
        object.resize(objectLength);
        status = ::BCryptGenerateSymmetricKey(algorithm, &keyHandle, object.data(), objectLength,
                                               const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0);
    }
    std::array<uint8_t, 16> ivCopy = iv;
    ULONG written = 0;
    if (status >= 0) status = ::BCryptDecrypt(keyHandle, const_cast<PUCHAR>(cipher.data()),
        static_cast<ULONG>(cipher.size()), nullptr, ivCopy.data(), static_cast<ULONG>(ivCopy.size()),
        output.data(), static_cast<ULONG>(output.size()), &written, BCRYPT_BLOCK_PADDING);
    if (keyHandle) ::BCryptDestroyKey(keyHandle);
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    if (status < 0) return fail("Windows CNG failed to decrypt the HLS AES-128 segment");
    output.resize(written);
    return output;
}

std::vector<AdtsFrame> parseAdtsFrames(std::span<const uint8_t> bytes) {
    static constexpr std::array<uint32_t, 13> sampleRates{
        96'000, 88'200, 64'000, 48'000, 44'100, 32'000, 24'000, 22'050, 16'000, 12'000, 11'025, 8'000, 7'350};
    std::vector<AdtsFrame> frames;
    for (size_t pos = 0; pos + 7 <= bytes.size();) {
        if (bytes[pos] != 0xFF || (bytes[pos + 1] & 0xF6) != 0xF0) {
            ++pos;
            continue;
        }
        const uint8_t rateIndex = (bytes[pos + 2] >> 2) & 0x0F;
        if (rateIndex >= sampleRates.size()) {
            ++pos;
            continue;
        }
        const uint8_t channelConfiguration = static_cast<uint8_t>(((bytes[pos + 2] & 1) << 2) | ((bytes[pos + 3] >> 6) & 3));
        static constexpr std::array<uint8_t, 8> channelCounts{2, 1, 2, 3, 4, 5, 6, 8};
        const uint8_t channels = channelCounts[channelConfiguration];
        const size_t headerBytes = (bytes[pos + 1] & 1) ? 7 : 9;
        const size_t frameBytes = ((bytes[pos + 3] & 3) << 11) | (bytes[pos + 4] << 3) | (bytes[pos + 5] >> 5);
        if (frameBytes < headerBytes || pos + frameBytes > bytes.size()) break;
        frames.push_back({pos, frameBytes, headerBytes, sampleRates[rateIndex], channels,
                          static_cast<uint8_t>(((bytes[pos + 2] >> 6) & 3) + 1), (bytes[pos + 1] & 0x08) == 0,
                          rateIndex, channelConfiguration,
                          static_cast<uint16_t>(1024 * (1 + (bytes[pos + 6] & 3)))});
        pos += frameBytes;
    }
    return frames;
}

LiveAudioFormat detectAudioFormat(std::span<const uint8_t> prefix) {
    if (prefix.size() >= 8 && std::memcmp(prefix.data() + 4, "ftyp", 4) == 0)
        return LiveAudioFormat::FragmentedMp4;
    if (prefix.size() >= 4 && prefix[0] == 'O' && prefix[1] == 'g' && prefix[2] == 'g' && prefix[3] == 'S') {
        if (prefix.size() < 27) return LiveAudioFormat::Unknown;
        const size_t segmentCount = prefix[26];
        const size_t bodyOffset = 27 + segmentCount;
        if (prefix.size() < bodyOffset) return LiveAudioFormat::Unknown;
        size_t packetBytes = 0;
        bool packetComplete = false;
        for (size_t i = 0; i < segmentCount; ++i) {
            const uint8_t lace = prefix[27 + i];
            packetBytes += lace;
            if (lace < 255) {
                packetComplete = true;
                break;
            }
        }
        if (!packetComplete || packetBytes > prefix.size() - bodyOffset) return LiveAudioFormat::Unknown;
        const auto packet = prefix.subspan(bodyOffset, packetBytes);
        if (packet.size() >= 8 && std::memcmp(packet.data(), "OpusHead", 8) == 0)
            return LiveAudioFormat::OggOpus;
        if (packet.size() >= 7 && packet[0] == 1 && std::memcmp(packet.data() + 1, "vorbis", 6) == 0)
            return LiveAudioFormat::OggVorbis;
        return LiveAudioFormat::Unknown;
    }
    if (prefix.size() >= 2 && prefix[0] == 0xff && (prefix[1] & 0xf6) == 0xf0)
        return LiveAudioFormat::AacAdts;
    if ((prefix.size() >= 3 && prefix[0] == 'I' && prefix[1] == 'D' && prefix[2] == '3') ||
        (prefix.size() >= 2 && prefix[0] == 0xff && (prefix[1] & 0xe0) == 0xe0))
        return LiveAudioFormat::Mp3;
    return LiveAudioFormat::Unknown;
}

bool looksLikeMpegTransportStream(std::span<const uint8_t> prefix) {
    constexpr size_t packetBytes = 188;
    return prefix.size() >= packetBytes * 3 && prefix[0] == 0x47 &&
           prefix[packetBytes] == 0x47 && prefix[packetBytes * 2] == 0x47;
}

void MpegTsAacDemuxer::feedPsi(std::vector<uint8_t>& section, std::span<const uint8_t> payload,
                               bool startsSection, bool isPat) {
    const auto dispatch = [this, isPat](std::span<const uint8_t> completed) {
        if (completed.size() < 8) return;
        const size_t end = completed.size() - 4; // exclude PSI CRC
        if (isPat && completed[0] == 0x00) {
            for (size_t pos = 8; pos + 4 <= end; pos += 4) {
                const uint16_t program = static_cast<uint16_t>((completed[pos] << 8) | completed[pos + 1]);
                if (program == 0) continue;
                const int pid = ((completed[pos + 2] & 0x1F) << 8) | completed[pos + 3];
                if (pmtPid_ != pid) {
                    pmtPid_ = pid;
                    aacPid_ = -1;
                    pmtSection_.clear();
                }
                break;
            }
        } else if (!isPat && completed[0] == 0x02 && completed.size() >= 12) {
            const size_t programInfoLength = ((completed[10] & 0x0F) << 8) | completed[11];
            size_t pos = 12 + programInfoLength;
            aacPid_ = -1;
            while (pos + 5 <= end) {
                const uint8_t streamType = completed[pos];
                const int elementaryPid = ((completed[pos + 1] & 0x1F) << 8) | completed[pos + 2];
                const size_t infoLength = ((completed[pos + 3] & 0x0F) << 8) | completed[pos + 4];
                if (pos + 5 + infoLength > end) break;
                if (streamType == 0x0F) {
                    aacPid_ = elementaryPid; // ISO/IEC 13818-7 AAC with ADTS framing
                    break;
                }
                pos += 5 + infoLength;
            }
        }
    };

    bool mayStartSection = startsSection;
    while (!payload.empty()) {
        if (section.empty()) {
            if (!mayStartSection) return;
            while (!payload.empty() && payload.front() == 0xFF) payload = payload.subspan(1);
            if (payload.empty()) return;
        }
        size_t needed = 3 - std::min<size_t>(section.size(), 3);
        if (section.size() >= 3) {
            const size_t total = 3 + (((section[1] & 0x0F) << 8) | section[2]);
            if (total < 8 || total > 1024) {
                section.clear();
                return;
            }
            if (section.size() == total) {
                dispatch(section);
                section.clear();
                if (!mayStartSection) return;
                continue;
            }
            needed = total - section.size();
        }
        const size_t count = std::min(needed, payload.size());
        section.insert(section.end(), payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(count));
        payload = payload.subspan(count);
        if (section.size() >= 3) {
            const size_t total = 3 + (((section[1] & 0x0F) << 8) | section[2]);
            if (total < 8 || total > 1024) {
                section.clear();
                return;
            }
            if (section.size() == total) {
                dispatch(section);
                section.clear();
                if (!mayStartSection) return;
            }
        }
        mayStartSection = startsSection;
    }
}

bool MpegTsAacDemuxer::finishPes(std::vector<uint8_t>& adts, std::string* error) {
    if (pes_.empty()) return true;
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (pes_.size() < 9 || pes_[0] != 0 || pes_[1] != 0 || pes_[2] != 1)
        return fail("invalid AAC PES header in MPEG-TS stream");
    const size_t payloadOffset = 9 + pes_[8];
    if (payloadOffset > pes_.size()) return fail("truncated AAC PES optional header");
    const size_t declaredLength = (static_cast<size_t>(pes_[4]) << 8) | pes_[5];
    const size_t packetEnd = declaredLength == 0 ? pes_.size() : std::min(pes_.size(), 6 + declaredLength);
    if (packetEnd < payloadOffset) return fail("invalid AAC PES packet length");
    adts.insert(adts.end(), pes_.begin() + static_cast<std::ptrdiff_t>(payloadOffset),
                pes_.begin() + static_cast<std::ptrdiff_t>(packetEnd));
    pes_.clear();
    return true;
}

bool MpegTsAacDemuxer::feed(std::span<const uint8_t> bytes, std::vector<uint8_t>& adts, std::string* error) {
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (finished_) return fail("MPEG-TS AAC demuxer is already finished");
    constexpr size_t packetBytes = 188;

    const auto processPacket = [&](std::span<const uint8_t> packet) -> bool {
        if (packet.size() != packetBytes || packet[0] != 0x47) return fail("invalid MPEG-TS packet sync");
        if (packet[1] & 0x80) return fail("transport error in MPEG-TS packet");
        const int pid = ((packet[1] & 0x1F) << 8) | packet[2];
        const bool payloadUnitStart = (packet[1] & 0x40) != 0;
        const uint8_t adaptationControl = (packet[3] >> 4) & 0x03;
        if (adaptationControl == 0) return fail("invalid MPEG-TS adaptation control");
        size_t payloadOffset = 4;
        if (adaptationControl & 0x02) {
            if (payloadOffset >= packet.size()) return fail("truncated MPEG-TS adaptation field");
            payloadOffset += 1 + packet[payloadOffset];
            if (payloadOffset > packet.size()) return fail("invalid MPEG-TS adaptation length");
        }
        if ((adaptationControl & 0x01) == 0 || payloadOffset == packet.size()) return true;
        std::span<const uint8_t> payload = packet.subspan(payloadOffset);

        if (pid == 0 || pid == pmtPid_) {
            std::vector<uint8_t>& section = pid == 0 ? patSection_ : pmtSection_;
            const bool isPat = pid == 0;
            if (payloadUnitStart) {
                if (payload.empty()) return fail("missing MPEG-TS PSI pointer field");
                const size_t pointer = payload[0];
                if (pointer > payload.size() - 1) return fail("invalid MPEG-TS PSI pointer field");
                if (pointer != 0 && !section.empty()) feedPsi(section, payload.subspan(1, pointer), false, isPat);
                if (!section.empty()) section.clear();
                feedPsi(section, payload.subspan(1 + pointer), true, isPat);
            } else {
                feedPsi(section, payload, false, isPat);
            }
            return true;
        }

        if (pid != aacPid_) return true;
        if (payloadUnitStart && !finishPes(adts, error)) return false;
        if (pes_.size() + payload.size() > 1024 * 1024) return fail("AAC PES exceeds the 1 MiB demux limit");
        pes_.insert(pes_.end(), payload.begin(), payload.end());
        if (pes_.size() >= 9) {
            if (pes_[0] != 0 || pes_[1] != 0 || pes_[2] != 1) return fail("invalid AAC PES start code");
            const size_t declaredLength = (static_cast<size_t>(pes_[4]) << 8) | pes_[5];
            if (declaredLength != 0 && pes_.size() >= 6 + declaredLength && !finishPes(adts, error)) return false;
        }
        return true;
    };

    size_t offset = 0;
    if (!transportBytes_.empty()) {
        const size_t needed = packetBytes - transportBytes_.size();
        const size_t count = std::min(needed, bytes.size());
        transportBytes_.insert(transportBytes_.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count));
        offset += count;
        if (transportBytes_.size() == packetBytes) {
            if (!processPacket(transportBytes_)) return false;
            transportBytes_.clear();
        }
    }
    while (offset + packetBytes <= bytes.size()) {
        if (!processPacket(bytes.subspan(offset, packetBytes))) return false;
        offset += packetBytes;
    }
    transportBytes_.insert(transportBytes_.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset), bytes.end());
    if (transportBytes_.size() >= packetBytes) return fail("MPEG-TS packet assembly overflow");
    return true;
}

bool MpegTsAacDemuxer::finish(std::vector<uint8_t>& adts, std::string* error) {
    if (finished_) return true;
    if (!transportBytes_.empty()) {
        if (error) *error = "truncated MPEG-TS packet at end of stream";
        return false;
    }
    if (!finishPes(adts, error)) return false;
    finished_ = true;
    return true;
}

bool verifyOggPage(std::span<const uint8_t> page) {
    if (page.size() < 27 || page[0] != 'O' || page[1] != 'g' || page[2] != 'g' || page[3] != 'S' || page[4] != 0)
        return false;
    const size_t segmentCount = page[26];
    if (page.size() < 27 + segmentCount) return false;
    size_t bodyLength = 0;
    for (size_t i = 0; i < segmentCount; ++i) bodyLength += page[27 + i];
    if (page.size() != 27 + segmentCount + bodyLength) return false;
    const uint32_t expected = static_cast<uint32_t>(page[22]) | (static_cast<uint32_t>(page[23]) << 8) |
                              (static_cast<uint32_t>(page[24]) << 16) | (static_cast<uint32_t>(page[25]) << 24);
    uint32_t crc = 0;
    for (size_t i = 0; i < page.size(); ++i) {
        const uint8_t value = i >= 22 && i < 26 ? 0 : page[i];
        crc ^= static_cast<uint32_t>(value) << 24;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    return crc == expected;
}

bool RadioByteStream::push(std::span<const uint8_t> input) {
    size_t offset = 0;
    std::unique_lock lock(mutex_);
    while (offset < input.size()) {
        if (readOffset_ > 0 && (readOffset_ >= 64 * 1024 || readOffset_ == bytes_.size())) {
            bytes_.erase(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(readOffset_));
            readOffset_ = 0;
        }
        spaceReady_.wait(lock, [this] {
            return finished_ || bytes_.size() - readOffset_ < kMaxBufferedBytes;
        });
        if (finished_) return false;
        const size_t room = kMaxBufferedBytes - (bytes_.size() - readOffset_);
        const size_t count = std::min(room, input.size() - offset);
        bytes_.insert(bytes_.end(), input.begin() + static_cast<std::ptrdiff_t>(offset),
                      input.begin() + static_cast<std::ptrdiff_t>(offset + count));
        offset += count;
        dataReady_.notify_one();
    }
    return true;
}

int RadioByteStream::read(unsigned char* destination, int maxBytes) {
    if (!destination || maxBytes <= 0) return 0;
    std::unique_lock lock(mutex_);
    dataReady_.wait(lock, [this] { return finished_ || readOffset_ < bytes_.size(); });
    const size_t available = bytes_.size() - readOffset_;
    if (available == 0) return 0;
    const size_t count = std::min(available, static_cast<size_t>(maxBytes));
    std::memcpy(destination, bytes_.data() + readOffset_, count);
    readOffset_ += count;
    if (readOffset_ == bytes_.size()) {
        bytes_.clear();
        readOffset_ = 0;
    }
    lock.unlock();
    spaceReady_.notify_all();
    return static_cast<int>(count);
}

std::vector<uint8_t> RadioByteStream::peek(size_t maxBytes, std::chrono::milliseconds timeout) {
    if (maxBytes == 0) return {};
    std::unique_lock lock(mutex_);
    dataReady_.wait_for(lock, timeout, [this, maxBytes] {
        return finished_ || bytes_.size() - readOffset_ >= maxBytes;
    });
    const size_t count = std::min(maxBytes, bytes_.size() - readOffset_);
    return std::vector<uint8_t>(bytes_.begin() + static_cast<std::ptrdiff_t>(readOffset_),
                                bytes_.begin() + static_cast<std::ptrdiff_t>(readOffset_ + count));
}

void RadioByteStream::finish() {
    {
        std::lock_guard lock(mutex_);
        finished_ = true;
    }
    dataReady_.notify_all();
    spaceReady_.notify_all();
}

bool RadioByteStream::finished() const {
    std::lock_guard lock(mutex_);
    return finished_;
}

size_t RadioByteStream::bufferedBytes() const {
    std::lock_guard lock(mutex_);
    return bytes_.size() - readOffset_;
}

IcyDemuxer::IcyDemuxer(int metadataInterval, AudioCallback audio, TitleCallback title)
    : metadataInterval_(std::max(0, metadataInterval)), audioRemaining_(std::max(0, metadataInterval)),
      audio_(std::move(audio)), title_(std::move(title)) {}

void IcyDemuxer::feed(std::span<const uint8_t> bytes) {
    size_t pos = 0;
    while (pos < bytes.size()) {
        if (metadataInterval_ <= 0) {
            if (audio_) audio_(bytes.subspan(pos));
            return;
        }
        if (metadataRemaining_ == 0) {
            metadataRemaining_ = static_cast<int>(bytes[pos++]) * 16;
            metadata_.clear();
            if (metadataRemaining_ == 0) {
                metadataRemaining_ = -1;
                audioRemaining_ = metadataInterval_;
            }
            continue;
        }
        if (metadataRemaining_ > 0) {
            const size_t count = std::min<size_t>(metadataRemaining_, bytes.size() - pos);
            metadata_.insert(metadata_.end(), bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                             bytes.begin() + static_cast<std::ptrdiff_t>(pos + count));
            pos += count;
            metadataRemaining_ -= static_cast<int>(count);
            if (metadataRemaining_ == 0) {
                emitMetadata();
                metadataRemaining_ = -1;
                audioRemaining_ = metadataInterval_;
            }
            continue;
        }
        const size_t count = std::min<size_t>(audioRemaining_, bytes.size() - pos);
        if (count == 0) {
            metadataRemaining_ = 0;
            continue;
        }
        if (audio_) audio_(bytes.subspan(pos, count));
        pos += count;
        audioRemaining_ -= static_cast<int>(count);
        if (audioRemaining_ == 0) metadataRemaining_ = 0;
    }
}

void IcyDemuxer::emitMetadata() {
    while (!metadata_.empty() && metadata_.back() == 0) metadata_.pop_back();
    std::string text = utf8FromCodePage(metadata_, CP_UTF8);
    if (text.empty() && !metadata_.empty()) text = utf8FromCodePage(metadata_, 1254);
    if (text.empty() && !metadata_.empty()) text = utf8FromCodePage(metadata_, 1252);
    const std::string lowered = lower(text);
    const size_t start = lowered.find("streamtitle='");
    if (start == std::string::npos) return;
    const size_t valueStart = start + std::string_view("streamtitle='").size();
    const size_t valueEnd = text.find("';", valueStart);
    if (valueEnd == std::string::npos) return;
    const std::string value = trim(std::string_view(text).substr(valueStart, valueEnd - valueStart));
    if (!value.empty() && title_) title_(value);
}

bool HlsSession::poll(std::string_view playlistUrl, const FetchBytes& fetch, const ChunkCallback& onChunk,
                      std::string* error) {
    const auto fail = [error](std::string message) {
        if (error) *error = std::move(message);
        return false;
    };
    if (!fetch || !onChunk) return fail("HLS requires fetch and chunk callbacks");
    auto fetchChecked = [&](std::string_view url) -> std::optional<std::vector<uint8_t>> {
        std::string reason;
        if (!validateStationUrl(url, &reason)) {
            if (error) *error = "SSRF guard blocked HLS URL: " + reason;
            return std::nullopt;
        }
        std::string fetchError;
        auto bytes = fetch(url, fetchError);
        if (!bytes && error) *error = fetchError.empty() ? "HLS request failed" : fetchError;
        return bytes;
    };

    auto playlistBytes = fetchChecked(playlistUrl);
    if (!playlistBytes) return false;
    std::string activeUrl(playlistUrl);
    ParsedPlaylist playlist = parsePlaylist(activeUrl, "application/vnd.apple.mpegurl",
        std::string_view(reinterpret_cast<const char*>(playlistBytes->data()), playlistBytes->size()));
    if (playlist.kind == PlaylistKind::HlsMaster) {
        if (playlist.entries.empty()) return fail("HLS master playlist has no media variants");
        activeUrl = playlist.entries.front();
        playlistBytes = fetchChecked(activeUrl);
        if (!playlistBytes) return false;
        playlist = parsePlaylist(activeUrl, "application/vnd.apple.mpegurl",
            std::string_view(reinterpret_cast<const char*>(playlistBytes->data()), playlistBytes->size()));
    }
    if (playlist.kind != PlaylistKind::HlsMedia) return fail("URL did not return an HLS media playlist");
    _endList = playlist.endList;
    _refreshIntervalMs = std::clamp(playlist.targetDurationSeconds, 1, 60) * 500;

    for (const HlsSegment& segment : playlist.segments) {
        const std::string identity = std::to_string(segment.sequence) + "|" + segment.url;
        if (std::find(seenSegments_.begin(), seenSegments_.end(), identity) != seenSegments_.end()) continue;
        if (segment.mapUrl && *segment.mapUrl != mapUrl_) {
            auto map = fetchChecked(*segment.mapUrl);
            if (!map) return false;
            if (!onChunk(*segment.mapUrl, true, *map)) return fail("HLS chunk delivery stopped");
            mapUrl_ = *segment.mapUrl;
        }
        if (segment.keyUrl) {
            if (*segment.keyUrl != keyUrl_) {
                auto key = fetchChecked(*segment.keyUrl);
                if (!key) return false;
                if (key->size() != 16) return fail("HLS AES-128 key must contain exactly 16 bytes");
                key_ = std::move(*key);
                keyUrl_ = *segment.keyUrl;
            }
        } else {
            key_.clear();
            keyUrl_.clear();
        }
        auto bytes = fetchChecked(segment.url);
        if (!bytes) return false;
        if (segment.keyUrl) {
            if (key_.size() != 16) return fail("HLS AES-128 key was not loaded");
            std::array<uint8_t, 16> key{};
            std::copy(key_.begin(), key_.end(), key.begin());
            const auto iv = segment.iv.value_or(sequenceIv(segment.sequence));
            auto decrypted = decryptAes128Cbc(*bytes, key, iv, error);
            if (!decrypted) return false;
            bytes = std::move(decrypted);
        }
        if (!onChunk(segment.url, false, *bytes)) return fail("HLS chunk delivery stopped");
        seenSegments_.push_back(identity);
        if (seenSegments_.size() > 1024) seenSegments_.erase(seenSegments_.begin(), seenSegments_.begin() + 512);
    }
    return true;
}

bool readRawShoutcastTcp(std::string_view url, const std::atomic<bool>& stop,
                         const IcyDemuxer::AudioCallback& audio,
                         const IcyDemuxer::TitleCallback& title,
                         std::string* error) {
    WSADATA winsock{};
    if (::WSAStartup(MAKEWORD(2, 2), &winsock) != 0) {
        if (error) *error = "Winsock initialization failed";
        return false;
    }
    std::string current(url);
    for (int hop = 0; hop <= 5 && !stop.load(std::memory_order_relaxed); ++hop) {
        std::string redirect;
        std::string detail;
        const bool ok = rawShoutcastOnce(current, stop, audio, title, redirect, detail);
        if (!redirect.empty()) {
            const auto target = resolveUrl(current, redirect);
            std::string reason;
            if (!target || !validateStationUrl(*target, &reason)) {
                if (error) *error = "SSRF guard blocked Shoutcast redirect: " + reason;
                ::WSACleanup();
                return false;
            }
            const size_t colon = target->find(':');
            if (colon != std::string::npos && lower(std::string_view(*target).substr(0, colon)) == "https") {
                ::WSACleanup();
                return readShoutcastHttp(*target, stop, audio, title, error);
            }
            current = *target;
            continue;
        }
        if (error) *error = detail;
        ::WSACleanup();
        return ok;
    }
    ::WSACleanup();
    if (!stop.load(std::memory_order_relaxed) && error) *error = "too many Shoutcast redirects";
    return stop.load(std::memory_order_relaxed);
}

bool readShoutcastHttp(std::string_view url, const std::atomic<bool>& stop,
                       const IcyDemuxer::AudioCallback& audio,
                       const IcyDemuxer::TitleCallback& title,
                       std::string* error) {
    std::unique_ptr<IcyDemuxer> demux;
    const auto onHeaders = [&](const core::HttpStreamInfo& info) {
        demux = std::make_unique<IcyDemuxer>(info.icyMetaInterval, audio, title);
        return true;
    };
    const auto onChunk = [&](std::span<const uint8_t> bytes) {
        if (!demux || stop.load(std::memory_order_relaxed)) return false;
        demux->feed(bytes);
        return !stop.load(std::memory_order_relaxed);
    };
    return core::HttpClient::get().stream(
        url, {{"Icy-MetaData", "1"}}, onHeaders, onChunk,
        [&] { return stop.load(std::memory_order_relaxed); }, error);
}

} // namespace ot::audio::radio
