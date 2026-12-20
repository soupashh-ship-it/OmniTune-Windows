#include "core/MatchOverrides.h"

#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace ot::core {

using nlohmann::json;

namespace {

std::string lowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

bool isYouTubeHost(std::string_view hostLower) {
    return hostLower == "youtube.com" || hostLower == "www.youtube.com" ||
           hostLower == "m.youtube.com" || hostLower == "music.youtube.com" ||
           hostLower == "youtu.be";
}

} // namespace

bool isValidYouTubeVideoId(std::string_view id) {
    if (id.size() != 11) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '_';
    });
}

std::optional<std::string> parseYouTubeVideoId(std::string_view raw) {
    const std::string input = trim(raw);
    if (input.empty()) return std::nullopt;
    if (isValidYouTubeVideoId(input)) return input;

    // Require strict https:// scheme (reject http://, javascript:, file:, protocol-relative, etc.).
    const std::string lower = lowerAscii(input);
    if (!lower.starts_with("https://")) return std::nullopt;

    const std::string_view rest = std::string_view(input).substr(8);
    const size_t pathStart = rest.find_first_of("/?#");
    const std::string_view authority = rest.substr(0, pathStart);
    // Reject embedded credentials (userinfo@host).
    if (authority.empty() || authority.find('@') != std::string_view::npos) return std::nullopt;

    // Strip optional port :443 only.
    std::string_view host = authority;
    if (const size_t colon = authority.find(':'); colon != std::string_view::npos) {
        const std::string_view port = authority.substr(colon + 1);
        if (port != "443") return std::nullopt;
        host = authority.substr(0, colon);
    }
    const std::string hostLower = lowerAscii(host);
    if (!isYouTubeHost(hostLower)) return std::nullopt;

    if (pathStart == std::string_view::npos) return std::nullopt;
    const std::string_view tail = rest.substr(pathStart);
    const size_t hashPos = tail.find('#');
    const std::string_view noFrag = tail.substr(0, hashPos);
    const size_t qPos = noFrag.find('?');
    const std::string_view path = noFrag.substr(0, qPos);
    const std::string_view query = qPos == std::string_view::npos ? std::string_view{} : noFrag.substr(qPos + 1);

    if (hostLower == "youtu.be") {
        if (!path.starts_with('/')) return std::nullopt;
        const std::string_view seg = path.substr(1);
        const size_t nextSlash = seg.find('/');
        const std::string_view id = seg.substr(0, nextSlash);
        return isValidYouTubeVideoId(id) ? std::optional<std::string>(id) : std::nullopt;
    }

    // /watch?v=<id>
    if (path == "/watch" && !query.empty()) {
        size_t start = 0;
        while (start < query.size()) {
            const size_t amp = query.find('&', start);
            const std::string_view pair = query.substr(start, amp == std::string_view::npos ? query.size() - start : amp - start);
            if (pair.starts_with("v=")) {
                const std::string_view id = pair.substr(2);
                if (isValidYouTubeVideoId(id)) return std::string(id);
                return std::nullopt;
            }
            if (amp == std::string_view::npos) break;
            start = amp + 1;
        }
        return std::nullopt;
    }

    // /shorts/<id> or /embed/<id>
    for (std::string_view prefix : {"/shorts/", "/embed/", "/live/"}) {
        if (path.starts_with(prefix)) {
            const std::string_view seg = path.substr(prefix.size());
            const size_t nextSlash = seg.find('/');
            const std::string_view id = seg.substr(0, nextSlash);
            return isValidYouTubeVideoId(id) ? std::optional<std::string>(id) : std::nullopt;
        }
    }

    return std::nullopt;
}

std::string matchOverrideKey(std::string_view trackId, std::string_view title, std::string_view artist) {
    const std::string id = trim(trackId);
    if (!id.empty()) return lowerAscii(id);
    const std::string t = lowerAscii(trim(title));
    const std::string a = lowerAscii(trim(artist));
    if (t.empty()) return {};
    return "ta:" + t + "|" + a;
}

bool MatchOverrideStore::load(const fs::path& file) {
    std::lock_guard lock(_mutex);
    _entries.clear();
    const auto text = readFileUtf8(file);
    if (!text) return false;
    const json doc = json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return false;
    for (const auto& [key, val] : doc.items()) {
        if (!val.is_object()) continue;
        const auto vidIt = val.find("videoId");
        if (vidIt == val.end() || !vidIt->is_string()) continue;
        const std::string vid = vidIt->get<std::string>();
        if (!isValidYouTubeVideoId(vid)) continue;
        MatchOverride entry;
        entry.trackKey = lowerAscii(key);
        entry.videoId = vid;
        if (const auto it = val.find("matchedTitle"); it != val.end() && it->is_string())
            entry.matchedTitle = it->get<std::string>();
        if (const auto it = val.find("matchedArtist"); it != val.end() && it->is_string())
            entry.matchedArtist = it->get<std::string>();
        if (const auto it = val.find("durationMs"); it != val.end() && it->is_number_integer())
            entry.durationMs = it->get<int64_t>();
        if (const auto it = val.find("pinnedAtUnix"); it != val.end() && it->is_number_integer())
            entry.pinnedAtUnix = it->get<int64_t>();
        _entries[entry.trackKey] = std::move(entry);
    }
    return true;
}

bool MatchOverrideStore::save(const fs::path& file) const {
    json doc = json::object();
    {
        std::lock_guard lock(_mutex);
        for (const auto& [key, entry] : _entries) {
            if (!isValidYouTubeVideoId(entry.videoId)) continue;
            doc[key] = {
                {"videoId", entry.videoId},
                {"matchedTitle", entry.matchedTitle},
                {"matchedArtist", entry.matchedArtist},
                {"durationMs", entry.durationMs},
                {"pinnedAtUnix", entry.pinnedAtUnix},
            };
        }
    }
    return writeFileUtf8(file, doc.dump(2), /*withBom=*/false);
}

void MatchOverrideStore::pin(MatchOverride entry) {
    if (entry.trackKey.empty() || !isValidYouTubeVideoId(entry.videoId)) return;
    entry.trackKey = lowerAscii(entry.trackKey);
    std::lock_guard lock(_mutex);
    _entries[entry.trackKey] = std::move(entry);
}

bool MatchOverrideStore::unpin(std::string_view trackKey) {
    const std::string key = lowerAscii(trackKey);
    std::lock_guard lock(_mutex);
    return _entries.erase(key) > 0;
}

std::optional<MatchOverride> MatchOverrideStore::lookup(std::string_view trackKey) const {
    const std::string key = lowerAscii(trackKey);
    std::lock_guard lock(_mutex);
    const auto it = _entries.find(key);
    if (it == _entries.end()) return std::nullopt;
    return it->second;
}

std::optional<MatchOverride> MatchOverrideStore::lookupTrack(std::string_view trackId, std::string_view title,
                                                             std::string_view artist) const {
    std::lock_guard lock(_mutex);
    if (!trackId.empty()) {
        if (const auto it = _entries.find(lowerAscii(trackId)); it != _entries.end()) return it->second;
    }
    const std::string taKey = matchOverrideKey({}, title, artist);
    if (!taKey.empty()) {
        if (const auto it = _entries.find(taKey); it != _entries.end()) return it->second;
    }
    return std::nullopt;
}

size_t MatchOverrideStore::size() const {
    std::lock_guard lock(_mutex);
    return _entries.size();
}

} // namespace ot::core
