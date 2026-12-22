#include "audio/AltSource.h"

#include "core/Http.h"
#include "core/JsonSafe.h"
#include "core/Log.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdlib>

namespace ot::audio::alt {

using nlohmann::json;

namespace {

const std::vector<std::string> kPipedBuiltins{
    "https://api.piped.private.coffee",
    "https://pipedapi.ducks.party",
    "https://pipedapi.kavin.rocks",
    "https://pipedapi.leptons.xyz",
    "https://pipedapi.reallyaweso.me",
    "https://pipedapi.adminforge.de",
};

const std::vector<std::string> kInvidiousBuiltins{
    "https://invidious.ducks.party",
    "https://invidious.f5.si",
    "https://yewtu.be",
    "https://inv.vern.cc",
    "https://invidious.darkness.services",
    "https://invidious.materialio.us",
};

constexpr size_t kMaxJsonBytes = 4u << 20;

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool isValidVideoId(std::string_view id) {
    if (id.size() != 11) return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

std::string stripPort(std::string_view hostPort) {
    if (hostPort.empty()) return {};
    if (hostPort.front() == '[') {
        const size_t close = hostPort.find(']');
        return close == std::string_view::npos ? std::string(hostPort) : std::string(hostPort.substr(0, close + 1));
    }
    const size_t colon = hostPort.rfind(':');
    return colon == std::string_view::npos ? std::string(hostPort) : std::string(hostPort.substr(0, colon));
}

bool isLocalOrPrivateHost(std::string_view hostPort) {
    const std::string h = lowerAscii(stripPort(hostPort));
    if (h == "localhost" || h == "127.0.0.1" || h == "[::1]" || h == "::1") return true;
    if (h.rfind("10.", 0) == 0 || h.rfind("192.168.", 0) == 0 || h.rfind("169.254.", 0) == 0) return true;
    if (h.rfind("172.", 0) == 0) {
        const size_t dot = h.find('.', 4);
        if (dot != std::string::npos) {
            const int second = std::atoi(h.substr(4, dot - 4).c_str());
            if (second >= 16 && second <= 31) return true;
        }
    }
    return false;
}

bool isGoogleVideoHost(std::string_view hostPort) {
    const std::string h = lowerAscii(stripPort(hostPort));
    return h == "googlevideo.com" ||
           (h.size() > 16 && h.compare(h.size() - 16, 16, ".googlevideo.com") == 0);
}

bool isSoundCloudMediaHost(std::string_view hostPort) {
    const std::string h = lowerAscii(stripPort(hostPort));
    return h == "sndcdn.com" || (h.size() > 11 && h.compare(h.size() - 11, 11, ".sndcdn.com") == 0) ||
           h == "soundcloud.com" || (h.size() > 15 && h.compare(h.size() - 15, 15, ".soundcloud.com") == 0);
}

std::string resolveRelative(std::string_view base, std::string_view url) {
    if (url.empty()) return {};
    if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) return std::string(url);
    if (url.front() == '/' && !base.empty()) {
        std::string b(base);
        while (!b.empty() && b.back() == '/') b.pop_back();
        return b + std::string(url);
    }
    return std::string(url);
}

std::string urlEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xFu]);
            out.push_back(kHex[c & 0xFu]);
        }
    }
    return out;
}

std::string schemeOf(std::string_view url) {
    const size_t sep = url.find("://");
    if (sep == std::string_view::npos) return {};
    return lowerAscii(url.substr(0, sep));
}

bool safeHostnameChars(std::string_view hostPort) {
    if (hostPort.empty() || hostPort.size() > 253) return false;
    for (char c : hostPort) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '.' || c == '-' || c == ':' || c == '[' || c == ']';
        if (!ok) return false;
    }
    return true;
}

} // namespace

Kind parseKind(std::string_view value) {
    const std::string low = lowerAscii(value);
    if (low == "piped") return Kind::Piped;
    if (low == "invidious") return Kind::Invidious;
    return Kind::Off;
}

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::Piped: return "piped";
        case Kind::Invidious: return "invidious";
        case Kind::Off: break;
    }
    return "off";
}

std::string hostOf(std::string_view url) {
    const size_t sep = url.find("://");
    if (sep == std::string_view::npos) return {};
    std::string_view rest = url.substr(sep + 3);
    const size_t slash = rest.find_first_of("/?#");
    if (slash != std::string_view::npos) rest = rest.substr(0, slash);
    if (rest.find('@') != std::string_view::npos) return {};
    return lowerAscii(rest);
}

bool isAllowedHost(std::string_view host) {
    if (!safeHostnameChars(host)) return false;
    if (isGoogleVideoHost(host) || isSoundCloudMediaHost(host)) return true;
    for (const auto& b : kPipedBuiltins) {
        if (hostOf(b) == lowerAscii(host)) return true;
    }
    for (const auto& b : kInvidiousBuiltins) {
        if (hostOf(b) == lowerAscii(host)) return true;
    }
    return false;
}

std::optional<std::string> normalizeInstance(std::string_view input) {
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front()))) input.remove_prefix(1);
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back()))) input.remove_suffix(1);
    if (input.empty()) return std::nullopt;
    for (char c : input) {
        if (std::isspace(static_cast<unsigned char>(c)) || c == '?' || c == '#' || c == '\\' ||
            static_cast<unsigned char>(c) < 0x20)
            return std::nullopt;
    }
    std::string url(input);
    const size_t sep = url.find("://");
    if (sep == std::string::npos) {
        url = "https://" + url;
    } else {
        const std::string scheme = lowerAscii(std::string_view(url).substr(0, sep));
        if (scheme != "https" && scheme != "http") return std::nullopt;
        url.replace(0, sep, scheme);
    }
    while (!url.empty() && url.back() == '/') url.pop_back();
    const std::string host = hostOf(url);
    if (!safeHostnameChars(host) || host.empty() || host.front() == '.' || host.back() == '.') return std::nullopt;
    if (host.find('.') == std::string::npos && !isLocalOrPrivateHost(host)) return std::nullopt;
    // Plain HTTP allowed strictly for local/LAN instances.
    if (schemeOf(url) == "http" && !isLocalOrPrivateHost(host)) return std::nullopt;
    return url;
}

bool acceptableStreamUrl(std::string_view url, std::string_view instance, std::string_view declaredProxy) {
    if (url.empty() || instance.empty()) return false;
    const std::string sScheme = schemeOf(url);
    const std::string iScheme = schemeOf(instance);
    if (sScheme != "https" && !(sScheme == "http" && iScheme == "http")) return false;
    const std::string sHost = hostOf(url);
    const std::string iHost = hostOf(instance);
    if (!safeHostnameChars(sHost) || sHost.empty()) return false;

    if (sHost == iHost) return true;
    if (isGoogleVideoHost(sHost)) return true;
    if (!declaredProxy.empty()) {
        const std::string pHost = hostOf(declaredProxy);
        if (!pHost.empty() && sHost == pHost) {
            if (isLocalOrPrivateHost(pHost) && !isLocalOrPrivateHost(iHost)) return false;
            return true;
        }
    }
    return false;
}

VideoInfo parsePipedStreams(std::string_view body, std::string_view base) {
    VideoInfo info;
    if (body.size() > kMaxJsonBytes) return info;
    const json doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || doc.contains("error")) return info;
    info.title = ot::core::jsonStr(doc, "title");
    info.uploader = ot::core::jsonStr(doc, "uploader");
    info.durationSec = ot::core::jsonInt(doc, "duration");
    info.proxyUrl = ot::core::jsonStr(doc, "proxyUrl");
    if (doc.contains("audioStreams") && doc["audioStreams"].is_array()) {
        for (const auto& s : doc["audioStreams"]) {
            if (!s.is_object()) continue;
            AudioStream st;
            st.url = resolveRelative(base, ot::core::jsonStr(s, "url"));
            st.mimeType = ot::core::jsonStr(s, "mimeType");
            st.codec = ot::core::jsonStr(s, "codec");
            st.bitrate = ot::core::jsonInt(s, "bitrate");
            st.contentLength = ot::core::jsonInt64(s, "contentLength");
            st.itag = ot::core::jsonInt(s, "itag");
            st.muxed = !ot::core::jsonBool(s, "videoOnly") && st.mimeType.find("video/") == 0;
            const std::string trackType = lowerAscii(ot::core::jsonStr(s, "audioTrackType"));
            st.dubbed = !trackType.empty() && trackType.find("original") == std::string::npos;
            if (!st.url.empty() && !st.mimeType.empty()) info.streams.push_back(std::move(st));
        }
    }
    return info;
}

VideoInfo parseInvidiousVideo(std::string_view body, std::string_view base) {
    VideoInfo info;
    if (body.size() > kMaxJsonBytes) return info;
    const json doc = json::parse(body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || doc.contains("error")) return info;
    info.title = ot::core::jsonStr(doc, "title");
    info.uploader = ot::core::jsonStr(doc, "author");
    info.durationSec = ot::core::jsonInt(doc, "lengthSeconds");
    if (doc.contains("adaptiveFormats") && doc["adaptiveFormats"].is_array()) {
        for (const auto& s : doc["adaptiveFormats"]) {
            if (!s.is_object()) continue;
            const std::string type = ot::core::jsonStr(s, "type");
            if (type.rfind("audio/", 0) != 0) continue;
            AudioStream st;
            st.url = resolveRelative(base, ot::core::jsonStr(s, "url"));
            const size_t semi = type.find(';');
            st.mimeType = semi == std::string::npos ? type : type.substr(0, semi);
            const size_t cpos = type.find("codecs=\"");
            if (cpos != std::string::npos) {
                const size_t end = type.find('"', cpos + 8);
                if (end != std::string::npos) st.codec = type.substr(cpos + 8, end - (cpos + 8));
            }
            if (s.contains("bitrate")) {
                if (s["bitrate"].is_string()) st.bitrate = std::atoi(s["bitrate"].get<std::string>().c_str());
                else if (s["bitrate"].is_number()) st.bitrate = s["bitrate"].get<int>();
            }
            if (s.contains("clen") && s["clen"].is_string()) st.contentLength = std::atoll(s["clen"].get<std::string>().c_str());
            if (s.contains("itag")) {
                if (s["itag"].is_string()) st.itag = std::atoi(s["itag"].get<std::string>().c_str());
                else if (s["itag"].is_number()) st.itag = s["itag"].get<int>();
            }
            st.muxed = false;
            if (!st.url.empty() && !st.mimeType.empty()) info.streams.push_back(std::move(st));
        }
    }
    return info;
}

const AudioStream* pickStream(const std::vector<AudioStream>& streams, bool allowWebm, bool lowQuality) {
    const AudioStream* best = nullptr;
    auto eligible = [&](const AudioStream& s, bool allowMuxed) {
        if (s.dubbed) return false;
        if (s.muxed && !allowMuxed) return false;
        const std::string mime = lowerAscii(s.mimeType);
        const bool isWebm = mime.find("webm") != std::string::npos || lowerAscii(s.codec).find("opus") != std::string::npos;
        const bool isMp4 = mime.find("mp4") != std::string::npos || mime.find("m4a") != std::string::npos;
        if (isWebm && !allowWebm) return false;
        if (!isWebm && !isMp4) return false;
        return true;
    };
    auto better = [&](const AudioStream& a, const AudioStream& b) {
        if (lowQuality) {
            constexpr int kCap = 140'000;
            const bool aOk = a.bitrate > 0 && a.bitrate <= kCap;
            const bool bOk = b.bitrate > 0 && b.bitrate <= kCap;
            if (aOk != bOk) return aOk;
            return aOk ? (a.bitrate > b.bitrate) : (a.bitrate < b.bitrate);
        }
        return a.bitrate > b.bitrate;
    };
    for (bool allowMuxed : {false, true}) {
        for (const auto& s : streams) {
            if (!eligible(s, allowMuxed)) continue;
            if (!best || better(s, *best)) best = &s;
        }
        if (best) return best;
    }
    return nullptr;
}

std::vector<Target> buildFallbackOrder(Kind preferred, std::string_view customInstance) {
    std::vector<Target> out;
    if (preferred == Kind::Off) return out;
    if (auto norm = normalizeInstance(customInstance)) {
        out.push_back({preferred, *norm});
    }
    auto append = [&](Kind k, const std::vector<std::string>& list) {
        for (const auto& inst : list) {
            Target t{k, inst};
            if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(std::move(t));
        }
    };
    if (preferred == Kind::Piped) {
        append(Kind::Piped, kPipedBuiltins);
        append(Kind::Invidious, kInvidiousBuiltins);
    } else {
        append(Kind::Invidious, kInvidiousBuiltins);
        append(Kind::Piped, kPipedBuiltins);
    }
    return out;
}

const std::vector<std::string>& AltSourceClient::builtinInstances(Kind kind) {
    return kind == Kind::Invidious ? kInvidiousBuiltins : kPipedBuiltins;
}

Served AltSourceClient::resolveVideo(Kind preferred, std::string_view customInstance, std::string_view videoId,
                                     bool allowWebm, bool lowQuality, const std::atomic<bool>* cancel) {
    Served out;
    if (preferred == Kind::Off || !isValidVideoId(videoId)) {
        out.error = "alt source disabled or invalid video id";
        return out;
    }
    const auto order = buildFallbackOrder(preferred, customInstance);
    const std::string vid(videoId);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(18);
    std::string lastErr;
    for (const auto& target : order) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            out.error = "cancelled";
            return out;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            lastErr = "alt source budget exhausted";
            break;
        }
        const std::string endpoint = target.kind == Kind::Piped
                                         ? (target.instance + "/streams/" + vid)
                                         : (target.instance + "/api/v1/videos/" + vid + "?local=true");
        const auto resp = ot::core::HttpClient::get().get(endpoint, {{"Accept", "application/json"}});
        if (resp.status < 200 || resp.status >= 300 || resp.body.empty()) {
            lastErr = std::string(kindName(target.kind)) + " HTTP " + std::to_string(resp.status);
            continue;
        }
        const VideoInfo info = target.kind == Kind::Piped
                                   ? parsePipedStreams(resp.body, target.instance)
                                   : parseInvidiousVideo(resp.body, target.instance);
        const AudioStream* picked = pickStream(info.streams, allowWebm, lowQuality);
        if (!picked) {
            lastErr = std::string(kindName(target.kind)) + " returned no usable audio stream";
            continue;
        }
        if (!acceptableStreamUrl(picked->url, target.instance, info.proxyUrl)) {
            lastErr = std::string(kindName(target.kind)) + " stream URL rejected by host policy";
            continue;
        }
        out.ok = true;
        out.kind = target.kind;
        out.instance = target.instance;
        out.sourceLabel = std::string(kindName(target.kind)) + " " + hostOf(target.instance);
        out.stream = *picked;
        out.title = info.title;
        out.artist = info.uploader;
        ot::core::Log::info("AltSource", "resolved via " + out.sourceLabel + " vid=" + vid);
        return out;
    }
    out.error = lastErr.empty() ? "no backup source answered" : lastErr;
    return out;
}

Served AltSourceClient::resolveSoundCloud(std::string_view title, std::string_view artist, int64_t durationMs,
                                          const std::atomic<bool>* cancel) {
    Served out;
    if (title.empty()) {
        out.error = "empty SoundCloud query";
        return out;
    }
    if (cancel && cancel->load(std::memory_order_relaxed)) {
        out.error = "cancelled";
        return out;
    }
    // Lightweight public oEmbed / widget discovery without shipping a hardcoded client secret.
    const std::string q = artist.empty() ? std::string(title) : (std::string(artist) + " " + std::string(title));
    const std::string searchUrl =
        "https://api-v2.soundcloud.com/search/tracks?limit=5&q=" + urlEncode(q);
    const auto resp = ot::core::HttpClient::get().get(searchUrl, {{"Accept", "application/json"}});
    if (resp.status < 200 || resp.status >= 300 || resp.body.empty() || resp.body.size() > kMaxJsonBytes) {
        out.error = "SoundCloud search unavailable (HTTP " + std::to_string(resp.status) + ")";
        return out;
    }
    const json doc = json::parse(resp.body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || !doc.contains("collection") || !doc["collection"].is_array()) {
        out.error = "SoundCloud returned invalid payload";
        return out;
    }
    for (const auto& item : doc["collection"]) {
        if (!item.is_object()) continue;
        const int64_t dur = item.value("duration", int64_t{0});
        if (durationMs > 0 && dur > 0 && std::llabs(dur - durationMs) > 45'000) continue;
        if (!item.contains("media") || !item["media"].is_object()) continue;
        const auto& trans = item["media"];
        if (!trans.contains("transcodings") || !trans["transcodings"].is_array()) continue;
        for (const auto& t : trans["transcodings"]) {
            if (!t.is_object() || !t.contains("format") || !t["format"].is_object()) continue;
            const std::string proto = lowerAscii(t["format"].value("protocol", std::string()));
            if (proto != "progressive") continue;
            const std::string streamUrl = t.value("url", std::string());
            const std::string sHost = hostOf(streamUrl);
            if (schemeOf(streamUrl) != "https" || !isSoundCloudMediaHost(sHost)) continue;
            out.ok = true;
            out.sourceLabel = "soundcloud";
            out.instance = "https://soundcloud.com";
            out.stream.url = streamUrl;
            out.stream.mimeType = t["format"].value("mime_type", std::string("audio/mpeg"));
            out.stream.codec = "mp3";
            out.stream.bitrate = 128'000;
            out.title = item.value("title", std::string(title));
            if (item.contains("user") && item["user"].is_object()) {
                out.artist = item["user"].value("username", std::string(artist));
            }
            return out;
        }
    }
    out.error = "no matching SoundCloud progressive stream";
    return out;
}

} // namespace ot::audio::alt
