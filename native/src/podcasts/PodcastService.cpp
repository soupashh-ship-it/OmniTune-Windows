#include "podcasts/PodcastService.h"

#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"
#include "core/Version.h"
#include "remote/RemoteAuth.h"

#include <nlohmann/json.hpp>

#include <windows.h>
#include <netlistmgr.h>
#include <shlwapi.h>
#include <wininet.h>
#include <xmllite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <limits>
#include <mutex>
#include <unordered_set>

namespace ot::podcasts {

namespace fs = std::filesystem;
using nlohmann::json;
using Microsoft::WRL::ComPtr;

namespace {

constexpr const char* kTag = "Podcasts";
constexpr int64_t kMaxEpisodeBytes = 1024LL * 1024LL * 1024LL; // 1 GiB cap per episode
constexpr std::size_t kMaxXmlBytes = 8u * 1024 * 1024;
constexpr std::size_t kMaxOpmlBytes = 4u * 1024 * 1024;
constexpr std::size_t kMaxOpmlFeeds = 512;
constexpr std::size_t kMaxXmlDepth = 64;
constexpr std::size_t kMaxXmlElements = 50'000;
constexpr std::size_t kMaxXmlAttrs = 64;
constexpr std::size_t kMaxXmlTextBytes = 512u * 1024;
constexpr std::size_t kMaxFeedCacheFiles = 256;
constexpr uint64_t kMaxFeedCacheBytes = 32ull * 1024 * 1024;
constexpr std::size_t kMaxTranscriptCacheFiles = 128;
constexpr uint64_t kMaxTranscriptCacheBytes = 32ull * 1024 * 1024;

void appendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return;
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool isHttpOrHttpsUrl(std::string_view url) {
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) url.remove_prefix(1);
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back()))) url.remove_suffix(1);
    if (url.size() < 8 || url.size() > 2048) return false;
    auto eqCi = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    };
    const bool ok = (url.size() > 8 && eqCi(url.substr(0, 8), "https://")) ||
                    (url.size() > 7 && eqCi(url.substr(0, 7), "http://"));
    if (!ok) return false;
    for (unsigned char c : url) {
        if (c < 0x20u || c == 0x7Fu) return false;
    }
    return true;
}

int parseIntClamped(std::string_view s, int fallback = 0) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    int64_t v = fallback;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) return fallback;
    return static_cast<int>(std::clamp<int64_t>(v, (std::numeric_limits<int>::min)(), (std::numeric_limits<int>::max)()));
}

void prunePodcastCacheDir(const fs::path& dir, std::wstring_view ext, std::size_t maxFiles, uint64_t maxBytes) {
    if (dir.empty()) return;
    static std::mutex pruneMu;
    static std::unordered_map<std::wstring, std::chrono::steady_clock::time_point> lastPrune;
    static std::unordered_map<std::wstring, uint32_t> writeCounts;
    std::unique_lock lock(pruneMu, std::try_to_lock);
    if (!lock.owns_lock()) return;
    const std::wstring key = dir.wstring();
    const uint32_t wc = ++writeCounts[key];
    const auto now = std::chrono::steady_clock::now();
    if (auto it = lastPrune.find(key);
        it != lastPrune.end() && (now - it->second) < std::chrono::seconds(30) && wc < 16) {
        return;
    }
    writeCounts[key] = 0;
    lastPrune[key] = now;

    std::error_code dirEc;
    if (!fs::exists(dir, dirEc) || dirEc) return;
    struct CacheItem {
        fs::file_time_type mtime{};
        uint64_t size = 0;
        fs::path path;
    };
    std::vector<CacheItem> items;
    uint64_t total = 0;
    for (const auto& entry : fs::directory_iterator(dir, dirEc)) {
        std::error_code itemEc;
        if (!entry.is_regular_file(itemEc) || itemEc) continue;
        if (entry.path().extension().wstring() != ext) continue;
        const uint64_t sz = entry.file_size(itemEc);
        if (itemEc) continue;
        const auto mtime = entry.last_write_time(itemEc);
        if (itemEc) continue;
        total += sz;
        items.push_back({mtime, sz, entry.path()});
    }
    if (items.size() <= maxFiles && total <= maxBytes) return;
    std::sort(items.begin(), items.end(), [](const CacheItem& a, const CacheItem& b) { return a.mtime < b.mtime; });
    std::size_t remaining = items.size();
    for (const auto& item : items) {
        if (remaining <= maxFiles && total <= maxBytes) break;
        std::error_code rmEc;
        if (fs::remove(item.path, rmEc) && !rmEc) {
            --remaining;
            total = total >= item.size ? total - item.size : 0;
        }
    }
}

std::optional<std::string> readBoundedFile(const fs::path& p, std::size_t maxBytes) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return std::nullopt;
    const auto sz = fs::file_size(p, ec);
    if (ec || sz == 0 || sz > maxBytes) return std::nullopt;
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::string out(static_cast<std::size_t>(sz), '\0');
    in.read(out.data(), static_cast<std::streamsize>(sz));
    out.resize(static_cast<std::size_t>((std::max<std::streamsize>)(0, in.gcount())));
    return out.empty() ? std::nullopt : std::optional<std::string>(std::move(out));
}

std::wstring episodeKeySuffix(std::string_view episodeId) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : episodeId) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    wchar_t buf[24]{};
    std::swprintf(buf, 24, L" [%08llx]", static_cast<unsigned long long>(h & 0xFFFFFFFFULL));
    return buf;
}

bool isStrictlyInsideDir(const fs::path& dir, const fs::path& candidate) {
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(dir, ec);
    if (ec || base.empty()) return false;
    const fs::path resolved = fs::weakly_canonical(candidate, ec);
    if (ec || resolved.empty()) return false;
    auto bIt = base.begin();
    auto rIt = resolved.begin();
    for (; bIt != base.end(); ++bIt, ++rIt) {
        if (rIt == resolved.end()) return false;
        if (_wcsicmp(bIt->c_str(), rIt->c_str()) != 0) return false;
    }
    return rIt != resolved.end();
}

std::string trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool icontains(std::string_view hay, std::string_view needle) {
    return lowerAscii(hay).find(lowerAscii(needle)) != std::string::npos;
}

std::string urlEncode(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() + 16);
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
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

std::string htmlToText(std::string_view html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    std::string tag;
    for (std::size_t i = 0; i < html.size(); ++i) {
        const char c = html[i];
        if (c == '<') {
            inTag = true;
            tag.clear();
            continue;
        }
        if (inTag) {
            if (c == '>') {
                inTag = false;
                const std::string lt = lowerAscii(trimAscii(tag));
                if (lt.rfind("br", 0) == 0 || lt == "p" || lt == "/p" || lt == "div" || lt == "/div" ||
                    lt == "li" || lt == "/li") {
                    out += '\n';
                } else if (!out.empty() && out.back() != '\n' && out.back() != ' ') {
                    out += ' ';
                }
            } else if (tag.size() < 32) {
                tag.push_back(c);
            }
            continue;
        }
        if (c == '&') {
            const std::size_t semi = html.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                const std::string ent(html.substr(i + 1, semi - i - 1));
                if (ent == "amp") out += '&';
                else if (ent == "lt") out += '<';
                else if (ent == "gt") out += '>';
                else if (ent == "quot") out += '"';
                else if (ent == "apos" || ent == "#39") out += '\'';
                else if (ent == "nbsp") out += ' ';
                else if (!ent.empty() && ent[0] == '#') {
                    uint32_t cp = 0;
                    const bool isHex = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X');
                    const std::string_view digits = std::string_view(ent).substr(isHex ? 2 : 1);
                    const auto [endPtr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), cp, isHex ? 16 : 10);
                    if (ec == std::errc{} && endPtr == digits.data() + digits.size() && cp >= 32) {
                        appendUtf8Codepoint(out, cp);
                    }
                }
                i = semi;
                continue;
            }
        }
        out.push_back(c);
    }
    return trimAscii(out);
}

int64_t systemTimeToUnix(const SYSTEMTIME& st) {
    FILETIME ft{};
    if (!::SystemTimeToFileTime(&st, &ft)) return 0;
    ULARGE_INTEGER ui{};
    ui.LowPart = ft.dwLowDateTime;
    ui.HighPart = ft.dwHighDateTime;
    constexpr uint64_t kEpochDiff = 116444736000000000ULL;
    if (ui.QuadPart < kEpochDiff) return 0;
    return static_cast<int64_t>((ui.QuadPart - kEpochDiff) / 10000000ULL);
}

int64_t parsePubDateUnix(std::string_view text) {
    const std::string s = trimAscii(text);
    if (s.empty()) return 0;
    SYSTEMTIME st{};
    if (::InternetTimeToSystemTimeA(s.c_str(), &st, 0)) {
        return systemTimeToUnix(st);
    }
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
    if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &sec) >= 3 && y >= 1970) {
        st.wYear = static_cast<WORD>(y);
        st.wMonth = static_cast<WORD>(std::clamp(mo, 1, 12));
        st.wDay = static_cast<WORD>(std::clamp(d, 1, 31));
        st.wHour = static_cast<WORD>(std::clamp(h, 0, 23));
        st.wMinute = static_cast<WORD>(std::clamp(mi, 0, 59));
        st.wSecond = static_cast<WORD>(std::clamp(sec, 0, 59));
        return systemTimeToUnix(st);
    }
    return 0;
}

std::wstring sanitizeFileSegment(std::string_view name) {
    std::wstring w = ot::core::toWide(name);
    for (wchar_t& ch : w) {
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' || ch == L'/' || ch == L'\\' ||
            ch == L'|' || ch == L'?' || ch == L'*') {
            ch = L'_';
        }
    }
    while (!w.empty() && (w.back() == L' ' || w.back() == L'.')) w.pop_back();
    while (!w.empty() && w.front() == L' ') w.erase(w.begin());
    if (w.empty()) w = L"Unknown";
    std::wstring stem = w.substr(0, w.find(L'.'));
    std::transform(stem.begin(), stem.end(), stem.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    static constexpr std::array<std::wstring_view, 22> kReservedNames{
        L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7",
        L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"};
    if (std::find(kReservedNames.begin(), kReservedNames.end(), stem) != kReservedNames.end()) w.insert(w.begin(), L'_');
    if (w.size() > 100) w.resize(100);
    return w;
}

std::string formatDatePrefix(int64_t unixSec) {
    if (unixSec <= 0) return {};
    constexpr uint64_t kEpochDiff = 116444736000000000ULL;
    const uint64_t ticks = static_cast<uint64_t>(unixSec) * 10000000ULL + kEpochDiff;
    FILETIME ft{static_cast<DWORD>(ticks & 0xFFFFFFFFULL), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME st{};
    if (!::FileTimeToSystemTime(&ft, &st)) return {};
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u ", st.wYear, st.wMonth, st.wDay);
    return buf;
}

std::string episodeIdFor(std::string_view feedUrl, std::string_view guid) {
    const std::string hex = ot::remote::sha256Hex(std::string(feedUrl) + "\n" + std::string(guid));
    return "podcast:" + hex.substr(0, 16);
}

struct XmlAttr {
    std::string local;
    std::string value;
};

struct XmlEl {
    std::string ns;
    std::string local;
    std::string text;
    std::vector<XmlAttr> attrs;
    std::vector<XmlEl> children;

    std::string attr(std::string_view key) const {
        for (const auto& a : attrs) {
            if (a.local == key) return a.value;
        }
        return {};
    }

    const XmlEl* findChild(std::string_view name, std::string_view nsSub = {}) const {
        for (const auto& c : children) {
            if (c.local == name && (nsSub.empty() || icontains(c.ns, nsSub))) return &c;
        }
        return nullptr;
    }

    std::string childText(std::string_view name, std::string_view nsSub = {}) const {
        const auto* c = findChild(name, nsSub);
        return c ? trimAscii(c->text) : std::string{};
    }
};

std::optional<XmlEl> parseXmlDocument(std::string_view xml) {
    if (xml.empty() || xml.size() > kMaxXmlBytes) return std::nullopt;
    ComPtr<IStream> stream;
    stream.Attach(::SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()), static_cast<UINT>(xml.size())));
    if (!stream) return std::nullopt;
    ComPtr<IXmlReader> reader;
    if (FAILED(::CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr))) {
        return std::nullopt;
    }
    (void)reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
    (void)reader->SetProperty(XmlReaderProperty_MaxElementDepth, static_cast<LONG_PTR>(kMaxXmlDepth));
    if (FAILED(reader->SetInput(stream.Get()))) return std::nullopt;

    XmlEl root;
    root.local = "#root";
    std::vector<std::size_t> path;
    std::size_t elementCount = 0;
    auto tip = [&]() -> XmlEl* {
        XmlEl* cur = &root;
        for (std::size_t idx : path) cur = &cur->children[idx];
        return cur;
    };
    XmlNodeType node = XmlNodeType_None;
    while (reader->Read(&node) == S_OK) {
        if (node == XmlNodeType_Element) {
            if (++elementCount > kMaxXmlElements) return std::nullopt;
            if (path.size() >= kMaxXmlDepth) return std::nullopt;
            const wchar_t* loc = nullptr;
            const wchar_t* uri = nullptr;
            UINT locLen = 0;
            UINT uriLen = 0;
            if (SUCCEEDED(reader->GetLocalName(&loc, &locLen)) && loc) {
                (void)reader->GetNamespaceUri(&uri, &uriLen);
                XmlEl el;
                el.local = ot::core::toUtf8(std::wstring_view(loc, locLen));
                if (uri && uriLen > 0) el.ns = ot::core::toUtf8(std::wstring_view(uri, uriLen));
                const bool empty = reader->IsEmptyElement() != FALSE;
                if (reader->MoveToFirstAttribute() == S_OK) {
                    do {
                        if (el.attrs.size() >= kMaxXmlAttrs) break;
                        const wchar_t* aLoc = nullptr;
                        const wchar_t* aVal = nullptr;
                        UINT aLocLen = 0;
                        UINT aValLen = 0;
                        if (SUCCEEDED(reader->GetLocalName(&aLoc, &aLocLen)) && aLoc &&
                            SUCCEEDED(reader->GetValue(&aVal, &aValLen))) {
                            el.attrs.push_back({ot::core::toUtf8(std::wstring_view(aLoc, aLocLen)),
                                                aVal ? ot::core::toUtf8(std::wstring_view(aVal, aValLen))
                                                     : std::string{}});
                        }
                    } while (reader->MoveToNextAttribute() == S_OK);
                }
                XmlEl* parent = tip();
                parent->children.push_back(std::move(el));
                if (!empty) path.push_back(parent->children.size() - 1);
            }
        } else if (node == XmlNodeType_EndElement) {
            if (!path.empty()) path.pop_back();
        } else if (node == XmlNodeType_Text || node == XmlNodeType_CDATA) {
            const wchar_t* val = nullptr;
            UINT len = 0;
            if (SUCCEEDED(reader->GetValue(&val, &len)) && val && !path.empty()) {
                XmlEl* cur = tip();
                if (cur->text.size() < kMaxXmlTextBytes) {
                    std::string chunk = ot::core::toUtf8(std::wstring_view(val, len));
                    const std::size_t room = kMaxXmlTextBytes - cur->text.size();
                    if (chunk.size() > room) chunk.resize(room);
                    cur->text += chunk;
                }
            }
        }
    }
    if (root.children.empty()) return std::nullopt;
    return root;
}

std::string strVal(const json& obj, std::string_view key, std::string_view fallback = {}) {
    if (!obj.is_object()) return std::string(fallback);
    const auto it = obj.find(std::string(key));
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : std::string(fallback);
}

int64_t intVal(const json& obj, std::string_view key, int64_t fallback = 0) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) return fallback;
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number_unsigned()) {
        const uint64_t u = it->get<uint64_t>();
        return u > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())
                   ? (std::numeric_limits<int64_t>::max)()
                   : static_cast<int64_t>(u);
    }
    return fallback;
}

bool boolVal(const json& obj, std::string_view key, bool fallback = false) {
    if (!obj.is_object()) return fallback;
    const auto it = obj.find(std::string(key));
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
}

json showToStoreJson(const PodcastShow& show) {
    json eps = json::array();
    for (const auto& ep : show.episodes) {
        json chs = json::array();
        for (const auto& ch : ep.chapters) {
            chs.push_back({
                {"title", ch.title}, {"startMs", ch.startMs}, {"endMs", ch.endMs},
                {"imageUrl", ch.imageUrl}, {"url", ch.url},
            });
        }
        json trs = json::array();
        for (const auto& tr : ep.transcripts) {
            trs.push_back({{"url", tr.url}, {"mimeType", tr.mimeType}, {"language", tr.language}});
        }
        json epImgs = json::array();
        if (!ep.imageUrl.empty()) epImgs.push_back({{"url", ep.imageUrl}, {"width", 600}, {"height", 600}});
        eps.push_back({
            {"id", ep.id},
            {"showId", ep.showId},
            {"showName", ep.showName},
            {"title", ep.title},
            {"description", ep.description},
            {"audioUrl", ep.audioUrl},
            {"mimeType", ep.mimeType},
            {"publishedAt", ep.publishedAt},
            {"seasonNumber", ep.seasonNumber},
            {"episodeNumber", ep.episodeNumber},
            {"explicitContent", ep.explicitContent},
            {"durationMs", ep.durationMs},
            {"progressMs", ep.progressMs},
            {"completed", ep.completed},
            {"localFile", ep.localFile.empty() ? json(nullptr) : json(ot::core::toUtf8(ep.localFile.wstring()))},
            {"images", std::move(epImgs)},
            {"chapters", std::move(chs)},
            {"chaptersUrl", ep.chaptersUrl},
            {"transcripts", std::move(trs)},
        });
    }
    json imgs = json::array();
    if (!show.imageUrl.empty()) imgs.push_back({{"url", show.imageUrl}, {"width", 600}, {"height", 600}});
    return {
        {"id", show.id},
        {"feedUrl", show.feedUrl},
        {"name", show.name},
        {"publisher", show.publisher},
        {"description", show.description},
        {"images", std::move(imgs)},
        {"subscribed", show.subscribed},
        {"savedTimeMs", show.savedTimeMs},
        {"episodes", std::move(eps)},
    };
}

PodcastShow showFromStoreJson(const json& j) {
    PodcastShow sh;
    if (!j.is_object()) return sh;
    sh.id = strVal(j, "id");
    sh.feedUrl = strVal(j, "feedUrl");
    sh.name = strVal(j, "name");
    sh.publisher = strVal(j, "publisher");
    sh.description = strVal(j, "description");
    sh.subscribed = boolVal(j, "subscribed", true);
    sh.savedTimeMs = intVal(j, "savedTimeMs", 0);
    if (const auto im = j.find("images"); im != j.end() && im->is_array() && !im->empty() && (*im)[0].is_object()) {
        sh.imageUrl = strVal((*im)[0], "url");
    }
    if (const auto eps = j.find("episodes"); eps != j.end() && eps->is_array()) {
        for (const auto& ej : *eps) {
            if (sh.episodes.size() >= 500) break;
            if (!ej.is_object()) continue;
            PodcastEpisode ep;
            ep.id = strVal(ej, "id");
            ep.showId = strVal(ej, "showId", sh.feedUrl);
            ep.showName = strVal(ej, "showName", sh.name);
            ep.title = strVal(ej, "title");
            ep.description = strVal(ej, "description");
            ep.audioUrl = strVal(ej, "audioUrl");
            ep.mimeType = strVal(ej, "mimeType");
            ep.publishedAt = intVal(ej, "publishedAt", 0);
            ep.seasonNumber = static_cast<int>(intVal(ej, "seasonNumber", 0));
            ep.episodeNumber = static_cast<int>(intVal(ej, "episodeNumber", 0));
            ep.explicitContent = boolVal(ej, "explicitContent", false);
            ep.durationMs = intVal(ej, "durationMs", 0);
            ep.progressMs = intVal(ej, "progressMs", 0);
            ep.completed = boolVal(ej, "completed", false);
            const std::string lfStr = strVal(ej, "localFile");
            if (!lfStr.empty()) {
                std::error_code ec;
                const fs::path p(ot::core::toWide(lfStr));
                if (fs::exists(p, ec)) ep.localFile = p;
            }
            if (const auto im = ej.find("images"); im != ej.end() && im->is_array() && !im->empty() && (*im)[0].is_object()) {
                ep.imageUrl = strVal((*im)[0], "url");
            }
            if (ep.imageUrl.empty()) ep.imageUrl = sh.imageUrl;
            if (const auto chs = ej.find("chapters"); chs != ej.end() && chs->is_array()) {
                for (const auto& c : *chs) {
                    if (ep.chapters.size() >= 1000) break;
                    if (!c.is_object()) continue;
                    ep.chapters.push_back({strVal(c, "title"), intVal(c, "startMs", 0), intVal(c, "endMs", 0),
                                           strVal(c, "imageUrl"), strVal(c, "url")});
                }
            }
            ep.chaptersUrl = strVal(ej, "chaptersUrl");
            if (const auto trs = ej.find("transcripts"); trs != ej.end() && trs->is_array()) {
                for (const auto& t : *trs) {
                    if (ep.transcripts.size() >= 8) break;
                    if (!t.is_object()) continue;
                    ep.transcripts.push_back({strVal(t, "url"), strVal(t, "mimeType"), strVal(t, "language")});
                }
            }
            sh.episodes.push_back(std::move(ep));
        }
    }
    return sh;
}

} // namespace

struct PodcastService::Impl {
    fs::path podcastsState;
    fs::path podcastCache;
    fs::path downloadsRoot;
    mutable std::mutex mu;
    ot::core::PodcastStore store;
    HttpGetFn httpGetFn;

    Impl(fs::path stateFile, fs::path cacheDir, fs::path dlRoot)
        : podcastsState(std::move(stateFile)), podcastCache(std::move(cacheDir)), downloadsRoot(std::move(dlRoot)) {
        if (downloadsRoot.empty()) downloadsRoot = ot::core::AppPaths::defaultDownloadsDir();
        (void)store.load(podcastsState);
    }

    std::optional<std::string> fetchText(std::string_view url) const {
        if (httpGetFn) return httpGetFn(url);
        const auto res = ot::core::HttpClient::get().get(
            url, {{"User-Agent", "OmniTune/" OT_APP_VERSION " (+https://github.com/soupashh-ship-it/OmniTune-Windows)"}});
        if (!res.ok() || res.body.empty()) return std::nullopt;
        return res.body;
    }

    std::optional<std::string> fetchTranscriptText(std::string_view url, std::size_t maxBytes, std::string* errorOut) const {
        if (httpGetFn) {
            auto raw = httpGetFn(url);
            if (!raw || raw->empty()) return std::nullopt;
            if (raw->size() > maxBytes) {
                if (errorOut) *errorOut = "Transcript exceeds 4 MiB limit.";
                return std::nullopt;
            }
            return raw;
        }
        std::string body;
        int status = 0;
        bool tooLarge = false;
        std::string err;
        const bool ok = ot::core::HttpClient::get().stream(
            url, {{"User-Agent", "OmniTune/" OT_APP_VERSION " (+https://github.com/soupashh-ship-it/OmniTune-Windows)"}},
            [&](const ot::core::HttpStreamInfo& info) {
                status = info.status;
                if (status < 200 || status >= 300) return false;
                if (info.contentLength > static_cast<int64_t>(maxBytes)) {
                    tooLarge = true;
                    return false;
                }
                if (info.contentLength > 0) body.reserve(static_cast<std::size_t>(info.contentLength));
                return true;
            },
            [&](std::span<const uint8_t> chunk) {
                if (body.size() + chunk.size() > maxBytes) {
                    tooLarge = true;
                    return false;
                }
                body.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
                return true;
            },
            [&] { return tooLarge; }, &err);
        if (tooLarge) {
            if (errorOut) *errorOut = "Transcript exceeds 4 MiB limit.";
            return std::nullopt;
        }
        if (!ok || status < 200 || status >= 300 || body.empty()) {
            if (errorOut && !err.empty()) *errorOut = err;
            return std::nullopt;
        }
        return body;
    }

    fs::path transcriptCachePath(std::string_view url) const {
        return podcastCache / L"transcripts" / (ot::remote::sha256Hex(url).substr(0, 24) + ".txt");
    }

    std::optional<std::string> resolveAppleFeed(std::string_view appleId) const {
        std::string id(appleId);
        if (id.rfind("apple:", 0) == 0 || id.rfind("APPLE:", 0) == 0) id = id.substr(6);
        const auto raw = fetchText("https://itunes.apple.com/lookup?id=" + urlEncode(id) + "&entity=podcast");
        if (!raw) return std::nullopt;
        const json j = json::parse(*raw, nullptr, false);
        if (!j.is_object() || !j.contains("results") || !j["results"].is_array() || j["results"].empty()) {
            return std::nullopt;
        }
        const std::string f = strVal(j["results"][0], "feedUrl");
        return f.empty() ? std::nullopt : std::optional<std::string>(f);
    }
};

PodcastService::PodcastService(fs::path podcastsState, fs::path podcastCache, fs::path downloadsRoot)
    : _impl(std::make_unique<Impl>(std::move(podcastsState), std::move(podcastCache), std::move(downloadsRoot))) {}

PodcastService::~PodcastService() = default;

void PodcastService::setDownloadsRoot(fs::path dir) {
    if (dir.empty()) return;
    std::scoped_lock lock(_impl->mu);
    _impl->downloadsRoot = std::move(dir);
}

void PodcastService::setHttpGetForTests(HttpGetFn fn) {
    std::scoped_lock lock(_impl->mu);
    _impl->httpGetFn = std::move(fn);
}

std::vector<PodcastShow> PodcastService::subscriptions() const {
    std::scoped_lock lock(_impl->mu);
    std::vector<PodcastShow> out;
    out.reserve(_impl->store.subscriptions().size());
    for (const auto& sj : _impl->store.subscriptions()) out.push_back(showFromStoreJson(sj));
    return out;
}

std::optional<PodcastShow> PodcastService::findSubscription(std::string_view feedUrl) const {
    std::scoped_lock lock(_impl->mu);
    if (const auto* sj = _impl->store.findByFeedUrl(feedUrl)) return showFromStoreJson(*sj);
    return std::nullopt;
}

std::vector<PodcastShow> PodcastService::searchDirectory(std::string_view query, std::string_view region) const {
    std::vector<PodcastShow> list;
    const std::string cc = region.empty() ? "US" : std::string(region);
    const std::string trimmed = trimAscii(query);
    const std::string url = trimmed.empty()
                                ? ("https://itunes.apple.com/search?term=podcast&entity=podcast&limit=24&country=" +
                                   urlEncode(cc))
                                : ("https://itunes.apple.com/search?term=" + urlEncode(trimmed) +
                                   "&entity=podcast&limit=24");
    const auto raw = _impl->fetchText(url);
    if (!raw) return list;
    const json doc = json::parse(*raw, nullptr, false);
    if (!doc.is_object() || !doc.contains("results") || !doc["results"].is_array()) return list;
    for (const auto& item : doc["results"]) {
        if (!item.is_object()) continue;
        const std::string feed = strVal(item, "feedUrl");
        if (feed.empty()) continue;
        PodcastShow sh;
        sh.id = feed;
        sh.feedUrl = feed;
        sh.name = strVal(item, "collectionName");
        sh.publisher = strVal(item, "artistName");
        sh.imageUrl = strVal(item, "artworkUrl600", strVal(item, "artworkUrl100"));
        list.push_back(std::move(sh));
    }
    return list;
}

std::vector<PodcastShow> PodcastService::topCharts(std::string_view region) const {
    std::vector<PodcastShow> list;
    const std::string cc = region.empty() ? "us" : lowerAscii(region);
    const std::string url = "https://rss.applemarketingtools.com/api/v2/" + urlEncode(cc) + "/podcasts/top/24/podcasts.json";
    if (const auto raw = _impl->fetchText(url)) {
        const json doc = json::parse(*raw, nullptr, false);
        if (doc.is_object() && doc.contains("feed") && doc["feed"].contains("results") &&
            doc["feed"]["results"].is_array()) {
            for (const auto& item : doc["feed"]["results"]) {
                if (!item.is_object()) continue;
                const std::string aid = strVal(item, "id");
                if (aid.empty()) continue;
                PodcastShow sh;
                sh.id = "apple:" + aid;
                sh.feedUrl = sh.id;
                sh.name = strVal(item, "name");
                sh.publisher = strVal(item, "artistName");
                sh.imageUrl = strVal(item, "artworkUrl100");
                if (const auto pos = sh.imageUrl.find("100x100bb"); pos != std::string::npos) {
                    sh.imageUrl.replace(pos, 9, "600x600bb");
                }
                list.push_back(std::move(sh));
            }
        }
    }
    return list.empty() ? searchDirectory("", region) : list;
}

std::optional<PodcastShow> PodcastService::parseRssFeedXml(std::string_view xml, std::string_view feedUrl,
                                                           ot::core::PodcastStore* store) {
    const auto tree = parseXmlDocument(xml);
    if (!tree) return std::nullopt;
    const XmlEl* channel = nullptr;
    for (const auto& rootChild : tree->children) {
        if (const auto* ch = rootChild.findChild("channel")) {
            channel = ch;
            break;
        }
    }
    if (!channel) return std::nullopt;

    std::string showImg;
    if (const auto* itImg = channel->findChild("image", "itunes")) showImg = itImg->attr("href");
    if (showImg.empty()) {
        if (const auto* stdImg = channel->findChild("image")) showImg = stdImg->childText("url");
    }

    PodcastShow show;
    show.id = std::string(feedUrl);
    show.feedUrl = std::string(feedUrl);
    show.name = channel->childText("title");
    show.publisher = channel->childText("author", "itunes");
    show.description = htmlToText(channel->childText("description"));
    show.imageUrl = showImg;

    std::unordered_set<std::string> seenGuids;
    for (const auto& item : channel->children) {
        if (item.local != "item") continue;
        if (show.episodes.size() >= 300) break;

        const XmlEl* enc = item.findChild("enclosure");
        if (!enc) continue;
        const std::string audioUrl = trimAscii(enc->attr("url"));
        if (!isHttpOrHttpsUrl(audioUrl)) continue;

        std::string guid = item.childText("guid");
        if (guid.empty()) guid = audioUrl;
        const std::string epId = episodeIdFor(feedUrl, guid);
        if (!seenGuids.insert(epId).second) continue;

        std::string epImg;
        if (const auto* eImg = item.findChild("image", "itunes")) epImg = eImg->attr("href");
        if (epImg.empty()) epImg = showImg;

        const int64_t durMs = ot::core::parsePodcastDurationMs(item.childText("duration", "itunes"));
        const int64_t pubAt = parsePubDateUnix(item.childText("pubDate"));

        std::vector<nlohmann::json> rawChapters;
        if (const auto* psc = item.findChild("chapters", "simple-chapters")) {
            for (const auto& ch : psc->children) {
                if (ch.local != "chapter" || rawChapters.size() >= 1000) continue;
                const std::string chImg = ch.attr("image");
                const std::string chHref = ch.attr("href");
                rawChapters.push_back({
                    {"title", ch.attr("title")},
                    {"startMs", ot::core::parsePodcastChapterTimeMs(ch.attr("start"))},
                    {"endMs", int64_t{0}},
                    {"imageUrl", isHttpOrHttpsUrl(chImg) ? chImg : std::string{}},
                    {"url", isHttpOrHttpsUrl(chHref) ? chHref : std::string{}},
                });
            }
            ot::core::finishPodcastChapters(rawChapters, durMs);
        }

        std::vector<PodcastChapter> chapters;
        chapters.reserve(rawChapters.size());
        for (const auto& c : rawChapters) {
            chapters.push_back({strVal(c, "title"), intVal(c, "startMs", 0), intVal(c, "endMs", 0),
                                strVal(c, "imageUrl"), strVal(c, "url")});
        }

        std::string chaptersUrl;
        if (const auto* p2Ch = item.findChild("chapters", "podcastindex")) {
            const std::string candidate = trimAscii(p2Ch->attr("url"));
            if (isHttpOrHttpsUrl(candidate)) chaptersUrl = candidate;
        }

        std::vector<TranscriptLink> transcripts;
        for (const auto& child : item.children) {
            if (child.local == "transcript" && icontains(child.ns, "podcastindex") && transcripts.size() < 4) {
                const std::string u = trimAscii(child.attr("url"));
                if (isHttpOrHttpsUrl(u)) {
                    transcripts.push_back({u, child.attr("type"), child.attr("language")});
                }
            }
        }

        const std::string expStr = lowerAscii(item.childText("explicit", "itunes"));
        std::string rawDesc = item.childText("encoded", "content");
        if (rawDesc.empty()) rawDesc = item.childText("description");

        PodcastEpisode ep;
        ep.id = epId;
        ep.showId = std::string(feedUrl);
        ep.showName = show.name;
        ep.title = item.childText("title");
        if (ep.title.empty()) ep.title = "Episode";
        ep.description = htmlToText(rawDesc);
        ep.audioUrl = audioUrl;
        ep.mimeType = enc->attr("type");
        ep.publishedAt = pubAt;
        ep.seasonNumber = parseIntClamped(item.childText("season", "itunes"), 0);
        ep.episodeNumber = parseIntClamped(item.childText("episode", "itunes"), 0);
        ep.explicitContent = (expStr == "yes" || expStr == "true");
        ep.durationMs = durMs;
        ep.imageUrl = epImg;
        ep.chapters = std::move(chapters);
        ep.chaptersUrl = std::move(chaptersUrl);
        ep.transcripts = std::move(transcripts);

        if (store) {
            const auto [pos, comp] = store->progress(ep.id);
            ep.progressMs = pos;
            ep.completed = comp;
            if (const auto dl = store->downloadedFile(ep.id)) ep.localFile = *dl;
        }
        show.episodes.push_back(std::move(ep));
    }

    std::stable_sort(show.episodes.begin(), show.episodes.end(),
                     [](const PodcastEpisode& a, const PodcastEpisode& b) { return a.publishedAt > b.publishedAt; });
    return show;
}

std::optional<PodcastShow> PodcastService::fetchFeed(std::string_view feedUrlOrApple, bool forceRefresh) {
    std::string feedUrl(feedUrlOrApple);
    if (feedUrl.rfind("apple:", 0) == 0 || feedUrl.rfind("APPLE:", 0) == 0) {
        const auto resolved = _impl->resolveAppleFeed(feedUrl);
        if (!resolved) return std::nullopt;
        feedUrl = *resolved;
    }

    const std::string cacheKey = ot::remote::sha256Hex(feedUrl).substr(0, 24);
    const fs::path cachePath = _impl->podcastCache / ot::core::toWide(cacheKey + ".xml");
    std::optional<std::string> xml;

    if (!forceRefresh) {
        std::error_code ec;
        if (fs::is_regular_file(cachePath, ec)) {
            const auto lwt = fs::last_write_time(cachePath, ec);
            if (!ec) {
                const auto age = fs::file_time_type::clock::now() - lwt;
                if (age < std::chrono::minutes(30)) {
                    xml = readBoundedFile(cachePath, kMaxXmlBytes);
                }
            }
        }
    }

    if (!xml || xml->empty()) {
        xml = _impl->fetchText(feedUrl);
        if (!xml || xml->empty() || xml->size() > kMaxXmlBytes) return std::nullopt;
        std::error_code ec;
        fs::create_directories(cachePath.parent_path(), ec);
        (void)ot::core::writeFileUtf8(cachePath, *xml, false);
        prunePodcastCacheDir(cachePath.parent_path(), L".xml", kMaxFeedCacheFiles, kMaxFeedCacheBytes);
    }

    std::scoped_lock lock(_impl->mu);
    auto parsed = parseRssFeedXml(*xml, feedUrl, &_impl->store);
    if (!parsed) return std::nullopt;

    if (const auto* existing = _impl->store.findByFeedUrl(feedUrl)) {
        parsed->subscribed = true;
        parsed->savedTimeMs = intVal(*existing, "savedTimeMs", 0);
        (void)_impl->store.upsert(showToStoreJson(*parsed));
        (void)_impl->store.save();
    }
    return parsed;
}

bool PodcastService::subscribe(const PodcastShow& show) {
    std::scoped_lock lock(_impl->mu);
    PodcastShow copy = show;
    copy.subscribed = true;
    if (!_impl->store.subscribe(showToStoreJson(copy))) return false;
    return _impl->store.save();
}

bool PodcastService::unsubscribe(std::string_view feedUrl) {
    std::scoped_lock lock(_impl->mu);
    if (!_impl->store.unsubscribe(feedUrl)) return false;
    return _impl->store.save();
}

void PodcastService::togglePlayed(const PodcastEpisode& ep) {
    const int64_t nextPos = ep.completed ? 0 : ep.durationMs;
    const int64_t dur = ep.completed ? (std::max<int64_t>)(1, ep.durationMs) : (std::max<int64_t>)(0, ep.durationMs);
    std::scoped_lock lock(_impl->mu);
    (void)_impl->store.updateProgress(ep.id, nextPos, ep.completed ? 0 : dur);
    (void)_impl->store.save();
}

void PodcastService::updateProgress(std::string_view episodeId, int64_t posMs, int64_t durationMs) {
    std::scoped_lock lock(_impl->mu);
    (void)_impl->store.updateProgress(episodeId, posMs, durationMs);
    (void)_impl->store.save();
}

void PodcastService::addSavedTimeMs(std::string_view feedUrl, int64_t deltaMs) {
    if (deltaMs <= 0) return;
    std::scoped_lock lock(_impl->mu);
    (void)_impl->store.addSavedTime(feedUrl, deltaMs);
    (void)_impl->store.save();
}

int64_t PodcastService::totalSavedTimeMs() const {
    std::scoped_lock lock(_impl->mu);
    return _impl->store.totalSavedTimeMs();
}

std::vector<PodcastEpisode> PodcastService::recentEpisodesAcrossSubscriptions(std::size_t limit) const {
    std::vector<PodcastEpisode> all;
    for (auto& sh : subscriptions()) {
        for (auto& ep : sh.episodes) all.push_back(std::move(ep));
    }
    std::stable_sort(all.begin(), all.end(),
                     [](const PodcastEpisode& a, const PodcastEpisode& b) { return a.publishedAt > b.publishedAt; });
    if (all.size() > limit) all.resize(limit);
    return all;
}

std::vector<PodcastEpisode> PodcastService::downloadedEpisodes() const {
    std::vector<PodcastEpisode> out;
    std::error_code ec;
    for (auto& sh : subscriptions()) {
        for (auto& ep : sh.episodes) {
            if (!ep.localFile.empty() && fs::exists(ep.localFile, ec)) out.push_back(std::move(ep));
        }
    }
    return out;
}

std::optional<fs::path> PodcastService::downloadEpisode(const PodcastEpisode& ep, bool syncOnMetered,
                                                        bool bypassMetered,
                                                        std::function<void(double)> onProgress,
                                                        const std::atomic<bool>* cancel, std::string* errorOut) {
    if (ep.audioUrl.empty()) {
        if (errorOut) *errorOut = "Episode has no audio URL";
        return std::nullopt;
    }
    if (!bypassMetered && !syncOnMetered && isConnectionMetered()) {
        if (errorOut) *errorOut = "Skipped download on metered connection";
        return std::nullopt;
    }

    fs::path dlRoot;
    {
        std::scoped_lock lock(_impl->mu);
        dlRoot = _impl->downloadsRoot;
    }
    const std::string ext = (icontains(ep.mimeType, "mp4") || icontains(ep.audioUrl, ".m4a")) ? ".m4a" : ".mp3";
    const fs::path destDir = dlRoot / L"Podcasts" / sanitizeFileSegment(ep.showName);
    std::error_code ec;
    fs::create_directories(destDir, ec);
    const std::wstring stem = sanitizeFileSegment(formatDatePrefix(ep.publishedAt) + ep.title);
    const fs::path target = destDir / (stem + episodeKeySuffix(ep.id) + ot::core::toWide(ext));
    const fs::path temp = target.wstring() + L".tmp";

    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (errorOut) *errorOut = "Cannot open download target";
        return std::nullopt;
    }

    int64_t totalBytes = -1;
    int64_t doneBytes = 0;
    std::string streamErr;
    const bool ok = ot::core::HttpClient::get().stream(
        ep.audioUrl,
        {{"User-Agent", "OmniTune/" OT_APP_VERSION " (+https://github.com/soupashh-ship-it/OmniTune-Windows)"}},
        [&](const ot::core::HttpStreamInfo& info) {
            totalBytes = info.contentLength;
            if (totalBytes > kMaxEpisodeBytes) {
                streamErr = "Episode exceeds maximum download size";
                return false;
            }
            return info.status >= 200 && info.status < 300;
        },
        [&](std::span<const uint8_t> chunk) {
            if (doneBytes + static_cast<int64_t>(chunk.size()) > kMaxEpisodeBytes) {
                streamErr = "Episode exceeds maximum download size";
                return false;
            }
            out.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
            doneBytes += static_cast<int64_t>(chunk.size());
            if (onProgress && totalBytes > 0) {
                onProgress(std::clamp(static_cast<double>(doneBytes) / static_cast<double>(totalBytes), 0.0, 1.0));
            }
            return out.good();
        },
        [&] { return cancel && cancel->load(std::memory_order_relaxed); }, &streamErr);
    out.close();

    if (!ok || doneBytes == 0) {
        fs::remove(temp, ec);
        if (errorOut) *errorOut = streamErr.empty() ? "Download failed" : streamErr;
        return std::nullopt;
    }
    bool moved = false;
    DWORD lastErr = 0;
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (::MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        lastErr = ::GetLastError();
        if (lastErr != ERROR_SHARING_VIOLATION && lastErr != ERROR_ACCESS_DENIED) break;
        ::Sleep(40);
    }
    if (!moved) {
        fs::remove(temp, ec);
        if (errorOut) *errorOut = "Failed saving downloaded episode";
        return std::nullopt;
    }

    {
        std::scoped_lock lock(_impl->mu);
        (void)_impl->store.setDownloadedFile(ep.id, target);
        (void)_impl->store.save();
    }
    return target;
}

bool PodcastService::deleteEpisodeDownload(std::string_view episodeId) {
    std::scoped_lock lock(_impl->mu);
    const auto p = _impl->store.downloadedFile(episodeId);
    if (p) {
        const fs::path podcastsRoot = _impl->downloadsRoot / L"Podcasts";
        const DWORD attrs = ::GetFileAttributesW(p->c_str());
        const bool isReparse = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (!isReparse && isStrictlyInsideDir(podcastsRoot, *p)) {
            std::error_code ec;
            fs::remove(*p, ec);
        } else {
            ot::core::Log::warn(kTag, "Refused to delete podcast path outside downloads root");
        }
    }
    const bool cleared = _impl->store.clearDownloadedFile(episodeId);
    if (cleared) (void)_impl->store.save();
    return cleared;
}

std::vector<PodcastChapter> PodcastService::loadChapters(const PodcastEpisode& ep) const {
    if (!ep.chapters.empty()) return ep.chapters;
    if (ep.chaptersUrl.empty()) return {};
    const auto raw = _impl->fetchText(ep.chaptersUrl);
    if (!raw) return {};
    auto parsed = ot::core::parsePodcastChaptersJson(*raw);
    ot::core::finishPodcastChapters(parsed, ep.durationMs);
    std::vector<PodcastChapter> out;
    out.reserve(parsed.size());
    for (const auto& c : parsed) {
        out.push_back({strVal(c, "title"), intVal(c, "startMs", 0), intVal(c, "endMs", 0),
                       strVal(c, "imageUrl"), strVal(c, "url")});
    }
    return out;
}

std::vector<TranscriptLink> PodcastService::rankTranscriptLinks(const std::vector<TranscriptLink>& links) {
    auto score = [](const TranscriptLink& link) -> int {
        const std::string mime = lowerAscii(trimAscii(link.mimeType));
        std::string url = lowerAscii(trimAscii(link.url));
        if (const auto q = url.find('?'); q != std::string::npos) url.resize(q);
        if (mime.find("json") != std::string::npos || url.ends_with(".json")) return 4;
        if (mime == "text/vtt" || url.ends_with(".vtt")) return 3;
        if (mime.find("srt") != std::string::npos || mime.find("subrip") != std::string::npos || url.ends_with(".srt")) return 2;
        if (mime == "text/plain" || url.ends_with(".txt")) return 1;
        return 1;
    };
    std::vector<std::pair<int, TranscriptLink>> ranked;
    for (const auto& link : links) {
        const std::string u = trimAscii(link.url);
        if (u.size() < 8 || u.size() > 2048) continue;
        const std::string lu = lowerAscii(u);
        if (!lu.starts_with("https://") && !lu.starts_with("http://")) continue;
        ranked.emplace_back(score(link), TranscriptLink{u, trimAscii(link.mimeType), trimAscii(link.language)});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<TranscriptLink> out;
    out.reserve(ranked.size());
    for (auto& [_, link] : ranked) out.push_back(std::move(link));
    return out;
}

std::vector<ot::core::TranscriptCue> PodcastService::loadTranscript(const PodcastEpisode& ep,
                                                                    std::string* selectedUrlOut,
                                                                    std::string* errorOut) const {
    constexpr std::size_t kMaxTranscriptBytes = 4 * 1024 * 1024;
    if (selectedUrlOut) selectedUrlOut->clear();
    if (errorOut) errorOut->clear();
    const auto ranked = rankTranscriptLinks(ep.transcripts);
    if (ranked.empty()) return {};

    std::string lastError;
    for (const auto& link : ranked) {
        const fs::path cachePath = _impl->transcriptCachePath(link.url);
        std::string raw;
        bool fromCache = false;
        {
            std::error_code ec;
            if (fs::is_regular_file(cachePath, ec) && !ec) {
                const auto sz = fs::file_size(cachePath, ec);
                if (!ec && sz > 0 && sz <= kMaxTranscriptBytes) {
                    if (auto cached = ot::core::readFileUtf8(cachePath); cached && !cached->empty()) {
                        raw = std::move(*cached);
                        fromCache = true;
                    }
                }
            }
        }
        if (!fromCache) {
            std::string fetchErr;
            auto fetched = _impl->fetchTranscriptText(link.url, kMaxTranscriptBytes, &fetchErr);
            if (!fetched || fetched->empty()) {
                if (!fetchErr.empty()) lastError = std::move(fetchErr);
                continue;
            }
            raw = std::move(*fetched);
        }
        const std::string hint = link.mimeType.empty() ? link.url : (link.mimeType + " " + link.url);
        auto cues = ot::core::parsePodcastTranscriptAuto(raw, hint);
        if (cues.empty()) {
            lastError = "Transcript could not be parsed.";
            continue;
        }
        if (!fromCache) {
            std::error_code ec;
            fs::create_directories(cachePath.parent_path(), ec);
            (void)ot::core::writeFileUtf8(cachePath, raw, false);
            prunePodcastCacheDir(cachePath.parent_path(), L".txt", kMaxTranscriptCacheFiles, kMaxTranscriptCacheBytes);
        }
        if (selectedUrlOut) *selectedUrlOut = link.url;
        return cues;
    }
    if (errorOut && !lastError.empty()) *errorOut = std::move(lastError);
    return {};
}

std::vector<std::string> PodcastService::parseOpmlFeedUrls(std::string_view opmlXml) {
    std::vector<std::string> urls;
    if (opmlXml.size() > kMaxOpmlBytes) return urls;
    const auto tree = parseXmlDocument(opmlXml);
    if (!tree) return urls;
    std::vector<const XmlEl*> stack{&(*tree)};
    while (!stack.empty() && urls.size() < kMaxOpmlFeeds) {
        const XmlEl* el = stack.back();
        stack.pop_back();
        if (el->local == "outline") {
            const std::string xmlUrl = trimAscii(el->attr("xmlUrl"));
            if (isHttpOrHttpsUrl(xmlUrl)) urls.push_back(xmlUrl);
        }
        for (auto it = el->children.rbegin(); it != el->children.rend(); ++it) stack.push_back(&(*it));
    }
    return urls;
}

int PodcastService::importOpml(const fs::path& opmlPath, std::string* errorOut) {
    const auto xml = readBoundedFile(opmlPath, kMaxOpmlBytes);
    if (!xml) {
        if (errorOut) *errorOut = "Could not open OPML file or file exceeds 4 MiB limit";
        return 0;
    }
    int count = 0;
    for (const auto& feed : parseOpmlFeedUrls(*xml)) {
        if (const auto show = fetchFeed(feed, false)) {
            if (subscribe(*show)) ++count;
        }
    }
    return count;
}

bool PodcastService::exportOpml(const fs::path& opmlPath) const {
    const auto subs = subscriptions();
    std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                      "<opml version=\"2.0\"><head><title>OmniTune Podcasts</title></head><body>\n";
    for (const auto& s : subs) {
        xml += "  <outline type=\"rss\" text=\"" + xmlEscape(s.name) + "\" title=\"" + xmlEscape(s.name) +
               "\" xmlUrl=\"" + xmlEscape(s.feedUrl) + "\" />\n";
    }
    xml += "</body></opml>\n";
    std::error_code ec;
    fs::create_directories(opmlPath.parent_path(), ec);
    return ot::core::writeFileUtf8(opmlPath, xml, false);
}

bool PodcastService::isConnectionMetered() {
    ComPtr<INetworkListManager> nlm;
    HRESULT createHr = ::CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                          __uuidof(INetworkListManager),
                                          reinterpret_cast<void**>(nlm.GetAddressOf()));
    bool comInit = false;
    if (createHr == CO_E_NOTINITIALIZED) {
        comInit = SUCCEEDED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (comInit) {
            createHr = ::CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                          __uuidof(INetworkListManager),
                                          reinterpret_cast<void**>(nlm.GetAddressOf()));
        }
    }
    bool metered = false;
    if (SUCCEEDED(createHr) && nlm) {
        ComPtr<INetworkCostManager> ncm;
        if (SUCCEEDED(nlm.As(&ncm)) && ncm) {
            DWORD cost = 0;
            if (SUCCEEDED(ncm->GetCost(&cost, nullptr))) {
                constexpr DWORD kMeteredMask = NLM_CONNECTION_COST_FIXED | NLM_CONNECTION_COST_VARIABLE |
                                               NLM_CONNECTION_COST_OVERDATALIMIT | NLM_CONNECTION_COST_ROAMING;
                metered = (cost & kMeteredMask) != 0;
            }
        }
    }
    nlm.Reset();
    if (comInit) ::CoUninitialize();
    return metered;
}

} // namespace ot::podcasts
