#include "spotify/SpotifyHashRegistry.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <set>

namespace ot::spotify {

namespace {

using json = nlohmann::json;

constexpr const char* kWebPlayerUrl = "https://open.spotify.com/";
constexpr const char* kCdnHost = "https://open.spotifycdn.com";
constexpr std::string_view kBuildDir = "/cdn/build/web-player/";
constexpr const char* kCommunityRegistryUrl =
    "https://raw.githubusercontent.com/Jigen-Ohtsusuki/spotify-gql-registry/main/hashes.json";
constexpr size_t kMaxRegistryBytes = 1u << 20;
constexpr std::chrono::seconds kChunkBudget{45};
constexpr const char* kWebPlayerUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36";

bool isHex64(std::string_view s) {
    return s.size() == 64 &&
           std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool isIdentChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

bool isFileChar(char c) { return isIdentChar(c) || c == '.' || c == '-' || c == '~'; }

char asciiLowerChar(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool containsNoCase(std::string_view hay, std::string_view needle) {
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                       [](char a, char b) { return asciiLowerChar(a) == asciiLowerChar(b); }) != hay.end();
}

bool allowedSpotifyHost(std::string_view url) {
    return url.starts_with("https://open.spotifycdn.com/") || url.starts_with("https://open.spotify.com/");
}

std::string fileNameFromUrl(const std::string& url) {
    const size_t pos = url.rfind('/');
    return pos == std::string::npos ? url : url.substr(pos + 1);
}

int64_t nowUnixSec() { return core::nowUnixSeconds(); }

std::vector<std::pair<std::string, std::string>> parseFlatJsMap(std::string_view s) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    auto readQuoted = [&](std::string& v) {
        if (i >= s.size() || s[i] != '"') return false;
        const size_t end = s.find('"', i + 1);
        if (end == std::string_view::npos) return false;
        v.assign(s.substr(i + 1, end - i - 1));
        i = end + 1;
        return true;
    };
    while (i < s.size()) {
        std::string key, value;
        if (s[i] == '"') {
            if (!readQuoted(key)) return {};
        } else {
            const size_t start = i;
            while (i < s.size() && isIdentChar(s[i])) ++i;
            key.assign(s.substr(start, i - start));
        }
        if (key.empty() || i >= s.size() || s[i++] != ':' || !readQuoted(value)) return {};
        out.emplace_back(std::move(key), std::move(value));
        if (i < s.size() && s[i++] != ',') return {};
    }
    return out;
}

std::vector<std::string> splitCamelWords(const std::string& op) {
    std::vector<std::string> words;
    std::string word;
    auto flush = [&] {
        if (word.size() >= 4) words.push_back(word);
        word.clear();
    };
    for (char c : op) {
        if (c >= 'A' && c <= 'Z') flush();
        if (isIdentChar(c)) word.push_back(asciiLowerChar(c));
        else flush();
    }
    flush();
    return words;
}

int chunkMatchScore(const std::string& name, const std::vector<std::string>& words) {
    if (name.find_first_not_of("0123456789") == std::string::npos) return -1000;
    int score = 0;
    size_t i = 0;
    while (i < name.size()) {
        size_t e = name.find_first_of("-~_.", i);
        if (e == std::string::npos) e = name.size();
        const std::string seg = name.substr(i, e - i);
        i = e + 1;
        if (seg.empty() || seg == "xpui" || seg == "dwp" || seg == "root") continue;
        if (seg == "routes") {
            ++score;
            continue;
        }
        int best = -1;
        for (const auto& w : words) {
            if (seg == w) best = 3;
            else if (w == "modal" && (seg == "dialogs" || seg == "dialog")) best = 3;
            else if (best < 1 && seg.size() >= 4 && (seg.find(w) != std::string::npos || w.find(seg) != std::string::npos))
                best = 1;
        }
        score += best;
    }
    return score;
}

HashTextResponse defaultTextFetch(const std::string& url) {
    const core::HttpResponse resp = core::HttpClient::get().get(
        url, {{"User-Agent", kWebPlayerUserAgent}, {"Accept", "*/*"}});
    return {resp.error.empty() && resp.ok(), resp.status, resp.body, resp.error};
}

} // namespace

const std::vector<std::pair<const char*, const char*>>& HashRegistry::builtins() {
    static const std::vector<std::pair<const char*, const char*>> kBuiltins = {
        {"profileAttributes", "08ffb4730af3746e04a8301396f20875dbbce10c75243803091a9274eacc8ac0"},
        {"libraryV3", "390c78e5b951029bad359785e69b07b536a509c581cbcd0aded5e5067f187455"},
        {"fetchPlaylist", "243c0ba2736f16da721e3a227004bbcdb8df6c846f198bd478172e00aa1faf42"},
        {"fetchLibraryTracks", "087278b20b743578a6262c2b0b4bcd20d879c503cc359a2285baf083ef944240"},
        {"getAlbum", "6a74b456cd1735c9193d9e8ec8cc5184cad7ce13572210315229db3975964361"},
        {"queryArtistDiscographyAlbums", "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599"},
        {"queryArtistDiscographySingles", "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599"},
        {"queryArtistDiscographyCompilations", "5e07d323febb57b4a56a42abbf781490e58764aa45feb6e3dc0591564fc56599"},
        {"queryArtistAppearsOn", "9a4bb7a20d6720fe52d7b47bc001cfa91940ddf5e7113761460b4a288d18a4c1"},
        {"queryArtistOverview", "7f86ff63e38c24973a2842b672abe44c910c1973978dc8a4a0cb648edef34527"},
        {"searchDesktop", "d9f785900f0710b31c07818d617f4f7600c1e21217e80f5b043d1e78d74e6026"},
        {"home", "76243c78b0e20ecdbe41b794dec8cbe73f75e585b0a7201b8d2e84578412847a"},
        {"areEntitiesInLibrary", "134337999233cc6fdd6b1e6dbf94841409f04a946c5c7b744b09ba0dfe5a85ed"},
        {"addToLibrary", "1ad0d40b3c09660d818b9e770eb1e84745dfbe941df159a64f8772b6fa2bfc3a"},
        {"removeFromLibrary", "1ad0d40b3c09660d818b9e770eb1e84745dfbe941df159a64f8772b6fa2bfc3a"},
        {"addToPlaylist", "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990"},
        {"removeFromPlaylist", "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990"},
        {"moveItemsInPlaylist", "47b2a1234b17748d332dd0431534f22450e9ecbb3d5ddcdacbd83368636a0990"},
        {"queryWhatsNewFeed", "d889c8c936ab192af8ced595427f5ba2acdf63478fdc0a181c8d477f8322630e"},
        {"queryTrackCreditsGroupedModal", "5c109593bca8ea4cb28104e178820ff035418fb4694d34d10c89cc755fe64694"},
        {"searchTracks", "b02683192a98dde7966b5e6655a79eeb62713eab703eda9902c932818dd52751"},
        {"searchAlbums", "202cb3305e31e5a0767ba7925f28bd728cf8f8b0217e6da43909056071cd70e9"},
        {"searchArtists", "7bf95d754fdbe32c8b161fbbe54d1ae50974900df4dce4c8f1afcbcad153224d"},
        {"searchPlaylists", "d520014e748f9ea44f7707d8df1819867ac1205e8b7f3e28f22fe5fc858921b1"},
        {"searchPodcasts", "0195d9f61b43606d490bca64c3456e3593528cea6cc05c7e822c7c42beed0f4e"},
        {"searchUsers", "8f358dd82e62f61dd4ceaa9f8cd0889e644c9b707f1b724fbfb356a757cb7e5a"},
        {"queryShowMetadataV2", "b475447846f37cc426add800b995a7859c169c53c72b62de6338c0c40a5dacea"},
        {"ArtistConcerts", "ef53c43b865496b9890b7167eab1dc614a8949ef9451b3c41184ea888de8bd2b"},
        {"concert", "c871eb145f1d4a00b660d54a8bb6e9b8fe866825fdb46bc127fca95580716fd1"},
    };
    return kBuiltins;
}

std::string HashRegistry::builtin(std::string_view op) {
    for (const auto& [name, hash] : builtins()) {
        if (op == name) return hash;
    }
    return {};
}

std::vector<PersistedOp> extractPersistedOps(std::string_view js) {
    std::vector<std::pair<size_t, PersistedOp>> found;
    for (const std::string_view kind : {std::string_view("query"), std::string_view("mutation")}) {
        const std::string needle = "\",\"" + std::string(kind) + "\",\"";
        for (size_t p = js.find(needle); p != std::string_view::npos; p = js.find(needle, p + 1)) {
            size_t s = p;
            while (s > 0 && isIdentChar(js[s - 1])) --s;
            if (s == p || s == 0 || js[s - 1] != '"') continue;
            const size_t h = p + needle.size();
            if (h + 65 > js.size() || js[h + 64] != '"') continue;
            const std::string_view hash = js.substr(h, 64);
            if (!isHex64(hash)) continue;
            found.push_back({s, PersistedOp{std::string(js.substr(s, p - s)), std::string(kind), std::string(hash)}});
        }
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<PersistedOp> out;
    std::set<std::string, std::less<>> seen;
    for (auto& [pos, op] : found) {
        if (seen.insert(op.name).second) out.push_back(std::move(op));
    }
    return out;
}

std::vector<std::string> findBundleUrls(std::string_view html) {
    std::vector<std::string> out;
    for (size_t p = html.find(kBuildDir); p != std::string_view::npos; p = html.find(kBuildDir, p + 1)) {
        size_t e = p + kBuildDir.size();
        while (e < html.size() && isFileChar(html[e])) ++e;
        const std::string_view file = html.substr(p + kBuildDir.size(), e - p - kBuildDir.size());
        if (!file.starts_with("web-player.") || !file.ends_with(".js")) continue;
        size_t s = p;
        while (s > 0 && html[s - 1] != '"' && html[s - 1] != '\'' && html[s - 1] != '=' && html[s - 1] != ' ' &&
               html[s - 1] != '(') {
            --s;
        }
        const std::string_view origin = html.substr(s, p - s);
        std::string url = (origin.empty() ? std::string(kCdnHost) : std::string(origin)) + std::string(kBuildDir) +
                          std::string(file);
        if (!allowedSpotifyHost(url)) continue;
        if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(std::move(url));
    }
    return out;
}

std::vector<ChunkRef> findChunkUrls(std::string_view js, std::string_view baseUrl) {
    std::string base(baseUrl);
    constexpr std::string_view pp = ".p=\"https://";
    for (size_t p = js.find(pp); p != std::string_view::npos; p = js.find(pp, p + 1)) {
        const size_t s = p + 4;
        const size_t e = js.find('"', s);
        if (e != std::string_view::npos && e - s < 200 && js[e - 1] == '/' &&
            allowedSpotifyHost(js.substr(s, e - s))) {
            base.assign(js.substr(s, e - s));
            break;
        }
    }
    if (!base.empty() && base.back() != '/') base.push_back('/');

    constexpr std::string_view join = "+\".\"+({";
    for (size_t p = js.find(join); p != std::string_view::npos; p = js.find(join, p + 1)) {
        const size_t hs = p + join.size();
        const size_t he = js.find('}', hs);
        if (he == std::string_view::npos) break;
        if (js.substr(he, 24).find("+\".js\"") == std::string_view::npos) continue;
        const auto hashes = parseFlatJsMap(js.substr(hs, he - hs));
        if (hashes.empty()) continue;

        std::vector<std::pair<std::string, std::string>> names;
        const size_t ne = js.rfind("})[", p);
        if (ne != std::string_view::npos && p - ne < 32 && js.substr(ne, p - ne).find("]||") != std::string_view::npos) {
            const size_t ns = js.rfind("({", ne);
            if (ns != std::string_view::npos) names = parseFlatJsMap(js.substr(ns + 2, ne - ns - 2));
        }

        std::vector<ChunkRef> out;
        for (const auto& [id, hash] : hashes) {
            std::string name = id;
            for (const auto& [nid, n] : names) {
                if (nid == id) {
                    name = n;
                    break;
                }
            }
            out.push_back({name, base + name + "." + hash + ".js"});
        }
        return out;
    }
    return {};
}

QueryFailure classifyQueryFailure(int status, std::string_view body, std::string* variable) {
    if (status == 412 || containsNoCase(body, "invalid query hash") ||
        containsNoCase(body, "PersistedQueryNotFound") || containsNoCase(body, "persisted query not found")) {
        return QueryFailure::HashRejected;
    }
    if (status == 400 || (status >= 200 && status < 300)) {
        std::string name;
        for (size_t d = body.find('$'); d != std::string_view::npos && name.empty(); d = body.find('$', d + 1)) {
            size_t e = d + 1;
            while (e < body.size() && isIdentChar(body[e])) ++e;
            if (e > d + 1 && !(body[d + 1] >= '0' && body[d + 1] <= '9')) name.assign(body.substr(d + 1, e - d - 1));
        }
        if (!name.empty() || containsNoCase(body, "variable") || body.find("VALIDATION_") != std::string_view::npos) {
            if (variable) *variable = name;
            return QueryFailure::VariableError;
        }
    }
    return QueryFailure::Other;
}

int parseRetryAfter(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    if (value.empty() || value.size() > 9) return 0;
    int seconds = 0;
    for (char ch : value) {
        if (ch < '0' || ch > '9') return 0;
        seconds = seconds * 10 + (ch - '0');
    }
    return (std::min)(seconds, 86400);
}

HashDiscovery discoverHashes(const std::vector<std::string>& wanted, const TextFetcher& fetcher, int maxChunks,
                             const std::function<bool()>& shouldStop) {
    const TextFetcher fetch = fetcher ? fetcher : TextFetcher(defaultTextFetch);
    HashDiscovery d;
    const auto missing = [&] {
        std::vector<std::string> m;
        for (const auto& w : wanted) {
            if (!d.ops.contains(w)) m.push_back(w);
        }
        return m;
    };
    const auto isWanted = [&](const std::string& op) {
        return std::find(wanted.begin(), wanted.end(), op) != wanted.end();
    };

    bool reachable = true;
    const HashTextResponse htmlResp = fetch(kWebPlayerUrl);
    if (shouldStop && shouldStop()) return d;
    if (!htmlResp.ok) {
        reachable = htmlResp.status > 0;
        d.error = !htmlResp.error.empty() ? htmlResp.error : ("HTTP " + std::to_string(htmlResp.status));
    } else {
        const auto bundles = findBundleUrls(htmlResp.body);
        if (bundles.empty()) {
            d.error = "no web-player bundle referenced by open.spotify.com";
        } else {
            std::string mainJs;
            for (const auto& url : bundles) {
                if (shouldStop && shouldStop()) return d;
                const HashTextResponse jsResp = fetch(url);
                if (!jsResp.ok) {
                    reachable = jsResp.status > 0;
                    d.error = !jsResp.error.empty() ? jsResp.error : ("HTTP " + std::to_string(jsResp.status));
                    break;
                }
                for (auto& op : extractPersistedOps(jsResp.body)) d.ops.emplace(op.name, std::move(op));
                if (d.bundle.empty()) {
                    d.bundle = fileNameFromUrl(url);
                    mainJs = jsResp.body;
                }
            }
            if (!d.bundle.empty() && d.error.empty()) {
                d.complete = true;
                if (auto miss = missing(); !miss.empty() && maxChunks > 0) {
                    std::vector<std::string> words;
                    for (const auto& op : miss) {
                        for (auto& w : splitCamelWords(op)) words.push_back(std::move(w));
                    }
                    const std::string baseUrl = bundles[0].substr(0, bundles[0].rfind('/') + 1);
                    auto chunks = findChunkUrls(mainJs, baseUrl);
                    std::vector<std::pair<int, ChunkRef>> ranked;
                    ranked.reserve(chunks.size());
                    for (auto& c : chunks) ranked.emplace_back(chunkMatchScore(c.name, words), std::move(c));
                    std::stable_sort(ranked.begin(), ranked.end(),
                                     [](const auto& a, const auto& b) { return a.first > b.first; });
                    const auto deadline = std::chrono::steady_clock::now() + kChunkBudget;
                    for (const auto& [score, c] : ranked) {
                        (void)score;
                        if ((shouldStop && shouldStop()) || d.chunksScanned >= maxChunks || missing().empty()) break;
                        if (std::chrono::steady_clock::now() >= deadline) {
                            d.complete = reachable = false;
                            break;
                        }
                        if (!allowedSpotifyHost(c.url)) continue;
                        ++d.chunksScanned;
                        const HashTextResponse chunkResp = fetch(c.url);
                        if (!chunkResp.ok) {
                            if (chunkResp.status >= 400 && chunkResp.status < 500) continue;
                            d.complete = false;
                            if (chunkResp.status == 0) reachable = false;
                            break;
                        }
                        for (auto& op : extractPersistedOps(chunkResp.body)) {
                            const std::string name = op.name;
                            if (d.ops.emplace(name, std::move(op)).second && isWanted(name))
                                d.fromChunks.push_back(name);
                        }
                    }
                }
            }
        }
    }

    if (const auto miss = missing(); reachable && !miss.empty() && !(shouldStop && shouldStop())) {
        const HashTextResponse regResp = fetch(kCommunityRegistryUrl);
        if (regResp.ok && regResp.body.size() <= kMaxRegistryBytes) {
            const json j = json::parse(regResp.body, nullptr, false);
            const json& ops = j.is_object() && j.contains("operations") ? j["operations"] : json();
            if (ops.is_object()) {
                for (const auto& name : miss) {
                    const auto it = ops.find(name);
                    if (it == ops.end() || !it->is_object()) continue;
                    const auto hit = it->find("hash");
                    if (hit == it->end() || !hit->is_string()) continue;
                    const std::string hash = hit->get<std::string>();
                    if (!isHex64(hash)) continue;
                    const auto typeIt = it->find("type");
                    const std::string kind = typeIt != it->end() && typeIt->is_string() ? typeIt->get<std::string>()
                                                                                         : std::string("query");
                    d.ops.emplace(name, PersistedOp{name, kind, hash});
                    d.fromRegistry.push_back(name);
                }
            }
        }
    }
    return d;
}

HashRegistry& HashRegistry::instance() {
    static HashRegistry registry;
    return registry;
}

void HashRegistry::ensureLoadedLocked() {
    if (_loaded) return;
    _loaded = true;
    if (_path.empty()) _path = core::AppPaths::get().spotifyHashes;
    const auto raw = core::readFileUtf8(_path);
    if (!raw) return;
    const json j = json::parse(*raw, nullptr, false);
    if (!j.is_object()) return;

    if (const auto it = j.find("bundle"); it != j.end() && it->is_string()) _bundle = it->get<std::string>();
    if (const auto it = j.find("fetchedAt"); it != j.end() && it->is_number_integer())
        _fetchedAt = it->get<int64_t>();

    const auto readMap = [&j](const char* key) {
        std::map<std::string, std::string, std::less<>> out;
        if (const auto it = j.find(key); it != j.end() && it->is_object()) {
            for (const auto& [op, val] : it->items()) {
                if (val.is_string()) out[op] = val.get<std::string>();
            }
        }
        return out;
    };

    for (const auto& [op, h] : readMap("discovered")) {
        if (isHex64(h)) _discovered[op] = h;
    }
    if (const auto it = j.find("searched"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            if (item.is_string()) _searched.insert(item.get<std::string>());
        }
    }

    const auto replaced = readMap("replaced");
    for (const auto& [op, h] : readMap("hashes")) {
        if (!isHex64(h)) continue;
        const std::string b = builtin(op);
        const auto rep = replaced.find(op);
        if (!b.empty() && (rep == replaced.end() || rep->second != b)) continue;
        _adopted[op] = h;
        if (!b.empty()) _replaced[op] = b;
    }

    // Also ingest flat v0.2.1 dictionary format (`{ "opName": "<64-hex>", ... }`).
    for (const auto& [k, val] : j.items()) {
        if (!val.is_string()) continue;
        const std::string h = val.get<std::string>();
        if (!isHex64(h)) continue;
        if (!_adopted.contains(k)) _adopted[k] = h;
    }
}

void HashRegistry::saveLocked() {
    if (_path.empty()) _path = core::AppPaths::get().spotifyHashes;
    json hashes = json::object();
    json replaced = json::object();
    json discovered = json::object();
    for (const auto& [op, h] : _adopted) {
        if (!_transient.contains(op)) hashes[op] = h;
    }
    for (const auto& [op, h] : _replaced) {
        if (hashes.contains(op)) replaced[op] = h;
    }
    for (const auto& [op, h] : _discovered) discovered[op] = h;
    const json doc{{"bundle", _bundle},
                   {"fetchedAt", _fetchedAt},
                   {"hashes", std::move(hashes)},
                   {"replaced", std::move(replaced)},
                   {"discovered", std::move(discovered)},
                   {"searched", _searched}};
    core::writeFileUtf8(_path, doc.dump(2), true);
}

std::string HashRegistry::lookupLocked(std::string_view op) const {
    if (const auto it = _adopted.find(op); it != _adopted.end()) return it->second;
    if (std::string b = builtin(op); !b.empty()) return b;
    if (const auto it = _discovered.find(op); it != _discovered.end()) return it->second;
    return {};
}

void HashRegistry::adoptLocked(const std::string& op, const std::string& hash, std::string_view source) {
    const std::string b = builtin(op);
    _transient.erase(op);
    if (hash == b) {
        _adopted.erase(op);
        _replaced.erase(op);
    } else {
        _adopted[op] = hash;
        if (b.empty()) _replaced.erase(op);
        else _replaced[op] = b;
    }
    core::Log::info("SpotifyHash", "Adopted " + op + " (" + std::string(source) + ")");
}

std::string HashRegistry::getHash(std::string_view op) {
    std::lock_guard lock(_mutex);
    ensureLoadedLocked();
    return lookupLocked(op);
}

std::map<std::string, std::string, std::less<>> HashRegistry::snapshot() {
    std::lock_guard lock(_mutex);
    ensureLoadedLocked();
    std::map<std::string, std::string, std::less<>> out;
    for (const auto& [name, hash] : builtins()) out[name] = hash;
    for (const auto& [name, hash] : _discovered) out[name] = hash;
    for (const auto& [name, hash] : _adopted) out[name] = hash;
    return out;
}

std::string HashRegistry::bundle() {
    std::lock_guard lock(_mutex);
    ensureLoadedLocked();
    return _bundle;
}

std::string HashRegistry::heal(const std::string& op, const std::string& rejectedHash, const TextFetcher& fetcher,
                               const std::function<bool()>& shouldStop) {
    std::lock_guard healLock(_healMutex);
    std::string known;
    {
        std::lock_guard lock(_mutex);
        ensureLoadedLocked();
        if (std::string cur = lookupLocked(op); !cur.empty() && cur != rejectedHash) return cur;
        if (const auto it = _discovered.find(op); it != _discovered.end() && it->second != rejectedHash)
            known = it->second;

        const auto now = std::chrono::steady_clock::now();
        const int64_t age = nowUnixSec() - _fetchedAt;
        const bool scanFresh =
            _fetchedAt > 0 && age >= 0 && age < std::chrono::duration_cast<std::chrono::seconds>(kRefreshInterval).count();
        const auto last = _lastAttempt.find(op);
        const bool opThrottled = last != _lastAttempt.end() && now - last->second < kRefreshInterval;
        if (!known.empty() && (scanFresh || opThrottled)) {
            adoptLocked(op, known, _bundle.empty() ? "cached scan" : ("scan " + _bundle));
            saveLocked();
            return known;
        }
        if (opThrottled || (scanFresh && _searched.contains(op))) return {};
        _lastAttempt[op] = now;
    }

    const HashDiscovery d = discoverHashes({op}, fetcher, 40, shouldStop);
    const auto fromRegistry = [&](const std::string& name) {
        return std::find(d.fromRegistry.begin(), d.fromRegistry.end(), name) != d.fromRegistry.end();
    };

    std::lock_guard lock(_mutex);
    if (shouldStop && shouldStop()) {
        _lastAttempt.erase(op);
        return {};
    }
    if (d.ops.empty() && d.bundle.empty()) {
        if (known.empty()) return {};
        adoptLocked(op, known, _bundle.empty() ? "previous scan" : ("previous " + _bundle));
        saveLocked();
        return known;
    }
    if (!d.bundle.empty()) {
        if (d.bundle != _bundle) {
            _discovered.clear();
            _searched.clear();
        }
        for (const auto& [name, found] : d.ops) {
            if (!fromRegistry(name)) {
                _discovered[name] = found.hash;
                _searched.insert(name);
            }
        }
        if (d.complete) _searched.insert(op);
        _bundle = d.bundle;
        _fetchedAt = nowUnixSec();
    }

    std::string fresh;
    std::string source;
    if (const auto it = d.ops.find(op); it != d.ops.end()) {
        fresh = it->second.hash;
        source = fromRegistry(op) ? "community registry" : d.bundle;
    } else if (!known.empty() && (d.bundle.empty() || !d.complete)) {
        fresh = known;
        source = "older scan";
    }
    if (!fresh.empty() && fresh == rejectedHash) fresh.clear();
    if (!fresh.empty()) adoptLocked(op, fresh, source);
    saveLocked();
    return fresh;
}

void HashRegistry::setStorePath(std::filesystem::path path) {
    std::lock_guard healLock(_healMutex);
    std::lock_guard lock(_mutex);
    _path = std::move(path);
    _loaded = false;
    _adopted.clear();
    _replaced.clear();
    _discovered.clear();
    _searched.clear();
    _transient.clear();
    _bundle.clear();
    _fetchedAt = 0;
    _lastAttempt.clear();
}

void HashRegistry::setOverride(const std::string& op, const std::string& hash) {
    std::lock_guard lock(_mutex);
    ensureLoadedLocked();
    _adopted[op] = hash;
    _transient.insert(op);
}

} // namespace ot::spotify
