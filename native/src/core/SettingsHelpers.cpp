#include "core/SettingsHelpers.h"

#include "core/Util.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <set>

namespace ot::core {

namespace {

std::string trimAscii(std::string_view sv) {
    std::size_t b = 0;
    std::size_t e = sv.size();
    while (b < e && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string lowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

int parsePortDigits(std::string_view sv) {
    const std::string t = trimAscii(sv);
    if (t.empty() || t.size() > 5) return 0;
    int val = 0;
    for (char c : t) {
        if (c < '0' || c > '9') return 0;
        val = val * 10 + (c - '0');
    }
    return (val >= 1 && val <= 65535) ? val : 0;
}

struct FontEnumCtx {
    std::set<std::wstring> seen;
};

int CALLBACK enumFontProc(const LOGFONTW* lf, const TEXTMETRICW*, DWORD, LPARAM lParam) {
    if (!lf || !lParam) return 1;
    std::wstring name(lf->lfFaceName);
    if (name.empty() || name[0] == L'@') return 1; // skip vertical CJK alias fonts
    auto* ctx = reinterpret_cast<FontEnumCtx*>(lParam);
    ctx->seen.insert(std::move(name));
    return 1;
}

} // namespace

NormalizedProxy normalizeProxyHostPort(std::string_view hostInput, std::string_view portInput) {
    NormalizedProxy out;
    std::string h = trimAscii(hostInput);
    out.port = parsePortDigits(portInput);

    // Strip leading scheme if present.
    const auto schemePos = h.find("://");
    if (schemePos != std::string::npos) {
        const std::string scheme = lowerAscii(std::string_view(h).substr(0, schemePos));
        if (scheme == "http" || scheme == "https") out.inferredScheme = "http";
        else if (scheme == "socks5" || scheme == "socks5h" || scheme == "socks") out.inferredScheme = "socks5";
        h = h.substr(schemePos + 3);
    }

    // Strip any trailing path/query/slash.
    if (const auto slash = h.find_first_of("/?#"); slash != std::string::npos) {
        h.resize(slash);
    }
    // Strip embedded userinfo if pasted as user:pass@host:port.
    if (const auto at = h.rfind('@'); at != std::string::npos) {
        h = h.substr(at + 1);
    }

    // Split host:port (handling bracketed IPv6 like [::1]:8080).
    if (!h.empty() && h.front() == '[') {
        const auto close = h.find(']');
        if (close != std::string::npos) {
            const std::string ipv6 = h.substr(1, close - 1);
            if (close + 1 < h.size() && h[close + 1] == ':') {
                const int embeddedPort = parsePortDigits(std::string_view(h).substr(close + 2));
                if (embeddedPort > 0) out.port = embeddedPort;
            }
            h = ipv6;
        }
    } else {
        const auto firstColon = h.find(':');
        const auto lastColon = h.rfind(':');
        if (firstColon != std::string::npos && firstColon == lastColon) {
            const int embeddedPort = parsePortDigits(std::string_view(h).substr(lastColon + 1));
            if (embeddedPort > 0) {
                out.port = embeddedPort;
                h.resize(lastColon);
            }
        }
    }

    out.host = trimAscii(h);
    return out;
}

void secureZeroString(std::string& s) {
    if (!s.empty()) {
        ::SecureZeroMemory(s.data(), s.size());
    }
    s.clear();
    s.shrink_to_fit();
}

void secureZeroWString(std::wstring& s) {
    if (!s.empty()) {
        ::SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
    }
    s.clear();
    s.shrink_to_fit();
}

static bool isReparsePoint(const fs::path& p) {
    const DWORD attrs = ::GetFileAttributesW(p.c_str());
    return attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

static std::wstring canonicalLowerPath(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) {
        ec.clear();
        c = fs::absolute(p, ec).lexically_normal();
    }
    std::wstring s = c.make_preferred().wstring();
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    return s;
}

static bool isSameOrSubpath(const std::wstring& child, const std::wstring& parent) {
    if (child == parent) return true;
    return child.size() > parent.size() && child.starts_with(parent) &&
           (parent.back() == L'\\' || child[parent.size()] == L'\\');
}

uint64_t directorySizeBytes(const fs::path& dir, int* fileCountOut) {
    if (fileCountOut) *fileCountOut = 0;
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec) || isReparsePoint(dir)) return 0;
    uint64_t total = 0;
    int count = 0;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         it != end && !ec; it.increment(ec)) {
        const DWORD attrs = ::GetFileAttributesW(it->path().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) continue;
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) it.disable_recursion_pending();
            continue;
        }
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        std::error_code fec;
        const auto sz = it->file_size(fec);
        if (!fec) {
            total += static_cast<uint64_t>(sz);
            ++count;
        }
    }
    if (fileCountOut) *fileCountOut = count;
    return total;
}

StorageSummary computeStorageSummary(const fs::path& dataRoot,
                                     const fs::path& imageCacheDir,
                                     const fs::path& catalogCacheDir,
                                     const fs::path& audioCacheDir,
                                     const fs::path& crashReportsDir) {
    StorageSummary s;
    s.imageCacheBytes = directorySizeBytes(imageCacheDir);
    s.catalogCacheBytes = directorySizeBytes(catalogCacheDir);
    s.audioCacheBytes = directorySizeBytes(audioCacheDir);
    s.crashReportsBytes = directorySizeBytes(crashReportsDir, &s.crashReportCount);
    s.totalDataBytes = directorySizeBytes(dataRoot);
    // Avoid double-counting overlapping directories if any cache dir lives outside dataRoot.
    std::vector<std::wstring> countedRoots;
    if (!dataRoot.empty()) countedRoots.push_back(canonicalLowerPath(dataRoot));
    const std::pair<const fs::path*, uint64_t> extras[] = {
        {&imageCacheDir, s.imageCacheBytes},
        {&catalogCacheDir, s.catalogCacheBytes},
        {&audioCacheDir, s.audioCacheBytes},
        {&crashReportsDir, s.crashReportsBytes},
    };
    for (const auto& [dir, bytes] : extras) {
        if (!dir || dir->empty() || bytes == 0) continue;
        const std::wstring norm = canonicalLowerPath(*dir);
        bool covered = false;
        for (const auto& root : countedRoots) {
            if (isSameOrSubpath(norm, root)) {
                covered = true;
                break;
            }
        }
        if (!covered) {
            s.totalDataBytes += bytes;
            countedRoots.push_back(norm);
        }
    }
    return s;
}

uint64_t clearDirectoryContents(const fs::path& dir) {
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec) || isReparsePoint(dir)) return 0;
    uint64_t freed = 0;
    for (fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
        std::error_code sec;
        const fs::path p = it->path();
        if (isReparsePoint(p)) continue;
        if (it->is_directory(sec)) {
            freed += directorySizeBytes(p);
            fs::remove_all(p, sec);
        } else if (it->is_regular_file(sec)) {
            const auto sz = it->file_size(sec);
            if (fs::remove(p, sec) && !sec) freed += static_cast<uint64_t>(sz);
        }
    }
    return freed;
}

std::optional<std::size_t> resolveSettingsCardIndex(std::string_view slugOrRoute) {
    std::string s = lowerAscii(trimAscii(slugOrRoute));
    if (s.rfind("settings:", 0) == 0) s = s.substr(9);
    else if (s.rfind("settings/", 0) == 0) s = s.substr(9);
    if (s.empty()) return std::nullopt;

    if (s == "account" || s == "catalog" || s == "spotify") return 0;
    if (s == "downloads" || s == "download" || s == "sync") return 1;
    if (s == "playback" || s == "audio" || s == "output") return 2;
    if (s == "proxy" || s == "network" || s == "privacy") return 3;
    if (s == "services" || s == "podcasts" || s == "together" || s == "jam") return 4;
    if (s == "filters" || s == "content" || s == "blocklist" || s == "snooze") return 5;
    if (s == "video") return 6;
    if (s == "lyrics") return 7;
    if (s == "remote" || s == "phone") return 8;
    if (s == "updates" || s == "about") return 9;
    if (s == "general" || s == "startup" || s == "tray" || s == "language" || s == "system") return 10;
    if (s == "appearance" || s == "theme" || s == "motion" || s == "corners" || s == "font") return 11;
    if (s == "library" || s == "local" || s == "folders" || s == "bpm") return 12;
    if (s == "shortcuts" || s == "keybindings" || s == "hotkeys") return 13;
    if (s == "integrations" || s == "scrobble" || s == "discord" || s == "ytm") return 14;
    if (s == "storage" || s == "cache" || s == "crash") return 15;
    return std::nullopt;
}

std::vector<std::wstring> enumerateUiFonts(std::wstring_view query) {
    static const std::vector<std::wstring> kAllFonts = [] {
        std::vector<std::wstring> out;
        out.emplace_back(L"Bricolage Grotesque");
        out.emplace_back(L"JetBrains Mono");
        out.emplace_back(L"Segoe UI");

        FontEnumCtx ctx;
        if (HDC hdc = ::GetDC(nullptr)) {
            LOGFONTW lf{};
            lf.lfCharSet = DEFAULT_CHARSET;
            ::EnumFontFamiliesExW(hdc, &lf, &enumFontProc, reinterpret_cast<LPARAM>(&ctx), 0);
            ::ReleaseDC(nullptr, hdc);
        }
        for (const auto& name : ctx.seen) {
            if (name == L"Bricolage Grotesque" || name == L"JetBrains Mono" || name == L"Segoe UI") continue;
            out.push_back(name);
        }
        return out;
    }();

    if (query.empty()) return kAllFonts;
    std::wstring needle(query);
    std::transform(needle.begin(), needle.end(), needle.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    std::vector<std::wstring> filtered;
    for (const auto& f : kAllFonts) {
        std::wstring low = f;
        std::transform(low.begin(), low.end(), low.begin(),
                       [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
        if (low.find(needle) != std::wstring::npos) filtered.push_back(f);
    }
    return filtered;
}

std::optional<int> parseValidRemotePort(std::string_view text) {
    const int port = parsePortDigits(text);
    if (port < 1024 || port > 65535) return std::nullopt;
    return port;
}

std::wstring formatRelativeCheckTime(int64_t lastCheckEpochSec, int64_t nowEpochSec) {
    if (lastCheckEpochSec <= 0) return L"Never checked";
    const int64_t diff = nowEpochSec - lastCheckEpochSec;
    if (diff < 60) return L"Just now";
    if (diff < 3600) return std::to_wstring(diff / 60) + L"m ago";
    if (diff < 86400) return std::to_wstring(diff / 3600) + L"h ago";
    return std::to_wstring(diff / 86400) + L"d ago";
}

} // namespace ot::core
