#include "core/PlaylistLink.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <string>
#include <utility>

namespace ot::core {
namespace {

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string percentDecode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '+' ) {
            out.push_back(' ');
        } else if (input[i] == '%' && i + 2 < input.size() && hex(input[i + 1]) >= 0 && hex(input[i + 2]) >= 0) {
            out.push_back(static_cast<char>((hex(input[i + 1]) << 4) | hex(input[i + 2])));
            i += 2;
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

std::string queryValue(std::string_view query, std::string_view wanted) {
    while (!query.empty()) {
        if (query.front() == '?' || query.front() == '&') query.remove_prefix(1);
        const std::size_t end = query.find('&');
        const std::string_view pair = query.substr(0, end);
        const std::size_t equal = pair.find('=');
        if (lower(std::string(pair.substr(0, equal))) == wanted)
            return percentDecode(equal == std::string_view::npos ? std::string_view{} : pair.substr(equal + 1));
        if (end == std::string_view::npos) break;
        query.remove_prefix(end + 1);
    }
    return {};
}

PlaylistEntity entity(std::string_view raw) {
    const std::string value = lower(std::string(raw));
    if (value == "playlist") return PlaylistEntity::Playlist;
    if (value == "album") return PlaylistEntity::Album;
    if (value == "track" || value == "song") return PlaylistEntity::Track;
    return PlaylistEntity::Unknown;
}

} // namespace

std::optional<PlaylistLink> parsePlaylistLink(std::string_view rawUrl) {
    while (!rawUrl.empty() && std::isspace(static_cast<unsigned char>(rawUrl.front()))) rawUrl.remove_prefix(1);
    while (!rawUrl.empty() && std::isspace(static_cast<unsigned char>(rawUrl.back()))) rawUrl.remove_suffix(1);
    if (rawUrl.empty()) return std::nullopt;

    std::string url(rawUrl);
    if (url.find("://") == std::string::npos) url = "https://" + url;
    const std::size_t schemeEnd = url.find("://");
    const std::string scheme = lower(url.substr(0, schemeEnd));
    if (scheme != "http" && scheme != "https") return std::nullopt;
    const std::size_t authorityStart = schemeEnd + 3;
    const std::size_t pathStart = url.find_first_of("/?#", authorityStart);
    std::string authority = lower(url.substr(authorityStart, pathStart == std::string::npos
                                                              ? std::string::npos : pathStart - authorityStart));
    if (authority.empty() || authority.find('@') != std::string::npos || authority.find(':') != std::string::npos)
        return std::nullopt;
    if (authority.starts_with("www.")) authority.erase(0, 4);
    else if (authority.starts_with("m.")) authority.erase(0, 2);
    const std::string pathAndQuery = pathStart == std::string::npos ? "/" : url.substr(pathStart);
    const std::size_t queryStart = pathAndQuery.find('?');
    const std::size_t fragmentStart = pathAndQuery.find('#');
    const std::size_t pathEnd = (std::min)(queryStart == std::string::npos ? pathAndQuery.size() : queryStart,
                                           fragmentStart == std::string::npos ? pathAndQuery.size() : fragmentStart);
    const std::string path = pathAndQuery.substr(0, pathEnd);
    const std::string query = queryStart == std::string::npos ? ""
        : pathAndQuery.substr(queryStart, fragmentStart == std::string::npos ? std::string::npos : fragmentStart - queryStart);

    PlaylistLink result;
    result.normalizedUrl = url;
    if (authority == "youtube.com" || authority == "music.youtube.com" || authority == "youtu.be") {
        result.service = PlaylistService::YouTube;
        if (authority == "youtu.be") {
            std::smatch match;
            if (std::regex_search(path, match, std::regex(R"(^/([^/?#]+))"))) result.secondaryId = match[1].str();
        }
        result.id = queryValue(query, "list");
        if (!result.id.empty()) {
            result.entity = (result.id.starts_with("OLAK") || result.id.starts_with("MPRE"))
                                ? PlaylistEntity::Album : PlaylistEntity::Playlist;
        } else {
            std::smatch match;
            if (std::regex_search(path, match, std::regex(R"(^/browse/([^/?#]+))", std::regex::icase))) {
                result.id = match[1].str();
                result.entity = (result.id.starts_with("OLAK") || result.id.starts_with("MPRE"))
                                    ? PlaylistEntity::Album : PlaylistEntity::Playlist;
            }
        }
        if (!result.id.empty()) return result;
        return std::nullopt;
    }
    if (authority == "deezer.com" || authority == "link.deezer.com" || authority == "deezer.page.link" ||
        authority == "dzr.page.link") {
        result.service = PlaylistService::Deezer;
        if (authority != "deezer.com") return result; // importer resolves a short-link then reparses its final URL
        std::smatch match;
        const std::regex pattern(R"(^/(?:[a-z]{2}/)?(playlist|album|track)/([0-9]+)(?:/|$))", std::regex::icase);
        if (!std::regex_search(path, match, pattern)) return std::nullopt;
        result.entity = entity(match[1].str());
        result.id = match[2].str();
        return result;
    }
    if (authority == "music.apple.com" || authority == "itunes.apple.com") {
        result.service = PlaylistService::AppleMusic;
        std::smatch match;
        const std::regex pattern(R"(^/(?:([a-z]{2})/)?(playlist|album|song)(?:/[^/]+)?/([a-z0-9.\-]+)(?:/|$))",
                                 std::regex::icase);
        if (!std::regex_search(path, match, pattern)) return std::nullopt;
        result.storefront = match[1].matched ? lower(match[1].str()) : "us";
        result.entity = entity(match[2].str());
        result.id = match[3].str();
        if (result.entity == PlaylistEntity::Album && !queryValue(query, "i").empty()) {
            result.secondaryId = result.id;
            result.id = queryValue(query, "i");
            result.entity = PlaylistEntity::Track;
        }
        return result;
    }
    if (authority == "tidal.com" || authority == "listen.tidal.com") {
        result.service = PlaylistService::Tidal;
        std::smatch match;
        const std::regex pattern(R"(^/(?:browse/)?(playlist|album|track)/([A-Za-z0-9\-]+)(?:/|$))",
                                 std::regex::icase);
        if (!std::regex_search(path, match, pattern)) return std::nullopt;
        result.entity = entity(match[1].str());
        result.id = match[2].str();
        return result;
    }
    return std::nullopt;
}

} // namespace ot::core
