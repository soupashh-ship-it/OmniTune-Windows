#include "ytmusic/YtMusic.h"

#include "core/AppPaths.h"
#include "core/I18n.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "core/Util.h"
#include "core/YtmSync.h"

#include <windows.h>

#include <YoutubeExplode/Exceptions.hpp>
#include <YoutubeExplode/Music/MusicClient.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace ot::ytm {

namespace yte = YoutubeExplode;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {

constexpr const char* kSongs = "EgWKAQIIAWoMEA4QChADEAQQCRAF";
constexpr const char* kAlbums = "EgWKAQIYAWoMEA4QChADEAQQCRAF";
constexpr const char* kArtists = "EgWKAQIgAWoMEA4QChADEAQQCRAF";
constexpr const char* kFeaturedPlaylists = "EgeKAQQoADgBagwQDhAKEAMQBBAJEAU%3D";
constexpr const char* kCommunityPlaylists = "EgeKAQQoAEABagwQDhAKEAMQBBAJEAU%3D";

std::atomic<int> g_requests{0}, g_hits{0}, g_diskHits{0};
std::atomic<bool> g_shuttingDown{false};

std::mutex& clientMutex() {
    static auto* m = new std::mutex();
    return *m;
}
std::optional<yte::YoutubeClient>& clientSlot() {
    static auto* slot = new std::optional<yte::YoutubeClient>();
    return *slot;
}
std::mutex& activeSearchMutex() {
    static auto* m = new std::mutex();
    return *m;
}
std::condition_variable& activeSearchCv() {
    static auto* cv = new std::condition_variable();
    return *cv;
}
std::atomic<int> g_activeSearchWorkers{0};
std::deque<std::shared_ptr<yte::CancellationTokenSource>>& activeSearchCts() {
    static auto* q = new std::deque<std::shared_ptr<yte::CancellationTokenSource>>();
    return *q;
}
MusicTransport& transportSlot() {
    static auto* tr = new MusicTransport();
    return *tr;
}
std::filesystem::path& diskCacheDirSlot() {
    static auto* dir = new std::filesystem::path();
    return *dir;
}
std::string& signedInCookieSlot() {
    static auto* cookie = new std::string();
    return *cookie;
}
bool g_signedInCookieEnabled = false;

yte::YoutubeClient client() {
    std::lock_guard lock(clientMutex());
    auto& slot = clientSlot();
    if (!slot) {
        yte::YoutubeClientOptions o;
        yte::Http::HttpClientOptions httpOpts;
        httpOpts.timeout = std::chrono::seconds(6);
        o.httpClient = yte::Http::createDefaultHttpClient(httpOpts);
        const std::string lang = core::I18n::get().current();
        std::string reg = core::Settings::get().text("region");
        if (const auto nul = reg.find('\0'); nul != std::string::npos) reg.resize(nul);
        if (!lang.empty()) o.language = lang;
        if (!reg.empty()) o.region = reg;
        const auto& signedInCookie = signedInCookieSlot();
        if (g_signedInCookieEnabled && !signedInCookie.empty()) {
            std::string cookieCopy = signedInCookie;
            o.signedInHeaders = [cookieCopy](const std::string& origin) -> std::optional<yte::Http::Headers> {
                const auto sapisid = core::extractSapisidFromCookie(cookieCopy);
                if (!sapisid) return std::nullopt;
                return yte::Http::Headers{
                    {"Cookie", cookieCopy},
                    {"Authorization", core::buildSapisidHashHeader(*sapisid, core::nowUnixSeconds(), origin)},
                    {"Origin", origin},
                };
            };
        }
        slot.emplace(o);
    }
    return *slot;
}

MusicTransport currentTransport() {
    std::lock_guard lock(clientMutex());
    return transportSlot();
}

enum class Lang { Parse, Ui };

std::string activeUiLanguage() {
    if (const std::string lang = core::I18n::get().current(); !lang.empty()) return lang;
    return client().music().language();
}

Json send(const std::string& endpoint, Json body, const CT& ct, Lang lang = Lang::Parse, const std::string& query = {}) {
    if (g_shuttingDown.load(std::memory_order_acquire))
        throw ApiError(0, "YouTube Music client shutting down");
    yte::Music::MusicRequest r;
    r.endpoint = endpoint;
    r.body = body.dump();
    r.query = query;
    r.language = (lang == Lang::Parse) ? std::string("en") : activeUiLanguage();
    ++g_requests;
    std::string raw;
    try {
        if (auto tr = currentTransport()) raw = tr(r, ct);
        else raw = client().music().send(r, ct);
    } catch (const yte::Exceptions::RequestLimitExceededException& e) {
        throw ApiError(429, e.what());
    } catch (const yte::Exceptions::HttpRequestException& e) {
        if (e.statusCode() > 0) throw ApiError(e.statusCode(), e.what());
        throw;
    }
    auto j = Json::parse(raw, nullptr, false);
    if (j.is_discarded() || !j.is_object())
        throw ApiError(0, "YouTube Music answered " + endpoint + " with something that is not JSON");
    return j;
}

namespace disk {

constexpr uint64_t kDiskMax = 32ull << 20;
std::atomic<int> g_puts{0};

std::filesystem::path dir() {
    {
        std::lock_guard lock(clientMutex());
        if (!diskCacheDirSlot().empty()) return diskCacheDirSlot();
    }
    return core::AppPaths::get().ytmusicCache;
}

std::string keyOf(std::string_view s) {
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    char buf[20];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

void prune(Json& root) {
    static const std::unordered_set<std::string> noise = {
        "trackingParams", "clickTrackingParams", "loggingDirectives", "accessibility", "accessibilityData",
        "frameworkUpdates", "menu", "commandMetadata", "webCommandMetadata", "serviceEndpoint", "serviceEndpoints",
        "loggingContext", "contextualMenuHeaderRenderer", "toggledAccessibilityData", "accessibilityPlayData",
        "accessibilityPauseData", "responseContext", "shareEntityEndpoint", "feedbackEndpoint"};
    constexpr int kMaxJsonDepth = 64;
    std::vector<std::pair<Json*, int>> stack;
    stack.emplace_back(&root, 0);
    while (!stack.empty()) {
        auto [node, depth] = stack.back();
        stack.pop_back();
        if (!node || depth >= kMaxJsonDepth) continue;
        if (node->is_object()) {
            for (auto it = node->begin(); it != node->end();) {
                if (noise.contains(it.key())) it = node->erase(it);
                else {
                    stack.emplace_back(&(*it), depth + 1);
                    ++it;
                }
            }
        } else if (node->is_array()) {
            for (auto& v : *node) stack.emplace_back(&v, depth + 1);
        }
    }
}

void trim() {
    namespace fs = std::filesystem;
    static std::mutex trimMu;
    std::unique_lock lock(trimMu, std::try_to_lock);
    if (!lock.owns_lock()) return;
    std::error_code ec;
    struct File {
        fs::path path;
        fs::file_time_type at;
        uint64_t size = 0;
    };
    std::vector<File> files;
    uint64_t total = 0;
    for (const auto& e : fs::directory_iterator(dir(), ec)) {
        std::error_code itemEc;
        if (!e.is_regular_file(itemEc) || itemEc || e.path().extension() != L".json") continue;
        const auto mtime = e.last_write_time(itemEc);
        if (itemEc) continue;
        const uint64_t sz = e.file_size(itemEc);
        if (itemEc) continue;
        File f{e.path(), mtime, sz};
        total += f.size;
        files.push_back(std::move(f));
    }
    if (total <= kDiskMax) return;
    std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.at < b.at; });
    for (const auto& f : files) {
        if (total <= kDiskMax * 3 / 4) break;
        std::error_code rmEc;
        if (fs::remove(f.path, rmEc) && !rmEc) total -= std::min(total, f.size);
    }
}

std::optional<Json> get(const std::string& key, std::chrono::seconds ttl) {
    namespace fs = std::filesystem;
    const fs::path p = dir() / (key + ".json");
    std::error_code ec;
    const auto at = fs::last_write_time(p, ec);
    if (ec || fs::file_time_type::clock::now() - at > ttl) return std::nullopt;
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    auto j = Json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return std::nullopt;
    return j;
}

void put(const std::string& key, Json j) {
    namespace fs = std::filesystem;
    prune(j);
    std::error_code ec;
    const fs::path root = dir();
    fs::create_directories(root, ec);
    const fs::path tmp =
        root / (key + "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << j.dump();
        out.flush();
        if (!out) {
            out.close();
            std::error_code rmEc;
            fs::remove(tmp, rmEc);
            return;
        }
    }
    fs::rename(tmp, root / (key + ".json"), ec);
    if (ec) fs::remove(tmp, ec);
    if (g_puts++ % 32 == 0) trim();
}

} // namespace disk

Json browse(const std::string& browseId, const CT& ct, const std::string& params = {}, Lang lang = Lang::Parse,
            std::chrono::seconds diskTtl = std::chrono::seconds(0)) {
    std::string key;
    if (diskTtl.count() > 0) {
        key = disk::keyOf(browseId + "|" + params + "|" + (lang == Lang::Parse ? std::string("en") : activeUiLanguage()));
        if (auto hit = disk::get(key, diskTtl)) {
            ++g_diskHits;
            return std::move(*hit);
        }
    }
    Json body = {{"browseId", browseId}};
    if (!params.empty()) body["params"] = params;
    Json j = send("browse", std::move(body), ct, lang);
    if (!key.empty()) disk::put(key, j);
    return j;
}

std::string continuationQuery(const std::string& token) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string t;
    for (const unsigned char c : token) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~' || c == '%') {
            t += static_cast<char>(c);
        } else {
            t += '%';
            t += kHex[c >> 4];
            t += kHex[c & 15];
        }
    }
    return "ctoken=" + t + "&continuation=" + t + "&type=next";
}

template <class T>
class TtlCache {
public:
    TtlCache(std::chrono::seconds ttl, size_t max) : ttl_(ttl), max_(max) {}
    std::optional<T> get(const std::string& key) {
        std::lock_guard lock(m_);
        const auto it = map_.find(key);
        if (it == map_.end()) return std::nullopt;
        if (Clock::now() - it->second->at > ttl_) {
            order_.erase(it->second);
            map_.erase(it);
            return std::nullopt;
        }
        order_.splice(order_.begin(), order_, it->second);
        ++g_hits;
        return it->second->value;
    }
    void put(const std::string& key, T value) {
        std::lock_guard lock(m_);
        if (const auto it = map_.find(key); it != map_.end()) {
            order_.erase(it->second);
            map_.erase(it);
        }
        order_.push_front({key, Clock::now(), std::move(value)});
        map_[key] = order_.begin();
        while (order_.size() > max_) {
            map_.erase(order_.back().key);
            order_.pop_back();
        }
    }
    void clear() {
        std::lock_guard lock(m_);
        map_.clear();
        order_.clear();
    }

private:
    struct Entry {
        std::string key;
        Clock::time_point at;
        T value;
    };
    std::mutex m_;
    std::chrono::seconds ttl_;
    size_t max_;
    std::list<Entry> order_;
    std::unordered_map<std::string, typename std::list<Entry>::iterator> map_;
};

TtlCache<catalog::Album>& albums() {
    static auto* c = new TtlCache<catalog::Album>(30min, 48);
    return *c;
}
TtlCache<ArtistResult>& artists() {
    static auto* c = new TtlCache<ArtistResult>(15min, 32);
    return *c;
}
TtlCache<PlaylistPage>& playlists() {
    static auto* c = new TtlCache<PlaylistPage>(15min, 24);
    return *c;
}
TtlCache<catalog::SearchResults>& searches() {
    static auto* c = new TtlCache<catalog::SearchResults>(10min, 24);
    return *c;
}

constexpr std::chrono::seconds kAlbumTtl{7 * 24 * 3600}, kArtistTtl{24 * 3600}, kPlaylistTtl{6 * 3600}, kMoodsTtl{24 * 3600};

struct KindList {
    catalog::SearchResults results;
    std::string continuation;
    bool started = false, done = false;
    int phase = 0;   // playlists: 0 featured, 1 community
};
TtlCache<KindList>& kindLists() {
    static auto* c = new TtlCache<KindList>(10min, 48);
    return *c;
}

size_t countOf(const catalog::SearchResults& r, SearchKind kind) {
    switch (kind) {
    case SearchKind::Songs: return r.tracks.size();
    case SearchKind::Albums: return r.albums.size();
    case SearchKind::Artists: return r.artists.size();
    case SearchKind::Playlists: return r.playlists.size();
    case SearchKind::Videos: return r.videos.size();
    }
    return 0;
}

const char* paramsOf(SearchKind kind, int phase) {
    switch (kind) {
    case SearchKind::Songs: return kSongs;
    case SearchKind::Albums: return kAlbums;
    case SearchKind::Artists: return kArtists;
    case SearchKind::Playlists: return phase == 0 ? kFeaturedPlaylists : kCommunityPlaylists;
    case SearchKind::Videos: return "";
    }
    return kSongs;
}

void appendKind(catalog::SearchResults& into, catalog::SearchResults& from, SearchKind kind) {
    auto merge = [](auto& to, auto& more) {
        for (auto& v : more)
            if (std::none_of(to.begin(), to.end(), [&](const auto& o) { return o.id == v.id; }))
                to.push_back(std::move(v));
    };
    switch (kind) {
    case SearchKind::Songs: merge(into.tracks, from.tracks); break;
    case SearchKind::Albums: merge(into.albums, from.albums); break;
    case SearchKind::Artists: merge(into.artists, from.artists); break;
    case SearchKind::Playlists: merge(into.playlists, from.playlists); break;
    case SearchKind::Videos: merge(into.videos, from.videos); break;
    }
}

template <class T>
std::vector<T> sliceOf(const std::vector<T>& v, size_t offset, size_t count) {
    if (offset >= v.size()) return {};
    return std::vector<T>(v.begin() + static_cast<std::ptrdiff_t>(offset),
                          v.begin() + static_cast<std::ptrdiff_t>(std::min(v.size(), offset + count)));
}

ArtistResult artistResult(const std::string& id, const CT& ct) {
    const std::string channel = rawArtist(id);
    if (channel.empty()) throw ApiError(404, "not a YouTube Music artist id: " + id);
    if (auto hit = artists().get(channel)) return std::move(*hit);
    ArtistResult r = parseArtist(browse(channel, ct, {}, Lang::Parse, kArtistTtl), channel);
    if (r.page.artist.name.empty()) throw ApiError(404, "YouTube Music has no artist " + channel);
    if (!r.allAlbums.empty() && !r.page.albums.empty()) r.page.albumsTotal = static_cast<int>(r.page.albums.size()) + 1;
    if (!r.allSingles.empty() && !r.page.singles.empty())
        r.page.singlesTotal = static_cast<int>(r.page.singles.size()) + 1;
    if (!r.songsPlaylistId.empty()) {
        try {
            const PlaylistPage songs =
                parsePlaylist(browse("VL" + r.songsPlaylistId, ct, {}, Lang::Parse, kArtistTtl), r.songsPlaylistId);
            if (songs.tracks.size() >= r.page.topTracks.size()) {
                r.page.topTracks.assign(songs.tracks.begin(),
                                        songs.tracks.begin() + std::min<size_t>(20, songs.tracks.size()));
                for (auto& t : r.page.topTracks)
                    if (t.artists.empty()) t.artists = {{r.page.artist.id, r.page.artist.name}};
            }
        } catch (const yte::Exceptions::OperationCanceledException&) {
            throw;
        } catch (const std::exception& e) {
            core::Log::warn("ytmusic", "songs of " + channel + " not loaded: " + e.what());
        }
    }
    artists().put(channel, r);
    return r;
}

std::vector<catalog::Track> watchQueue(const std::string& videoId, const std::string& playlistId,
                                       const std::string& params, size_t max, const CT& ct) {
    Json body = {{"enablePersistentPlaylistPanel", true},
                 {"isAudioOnly", true},
                 {"tunerSettingValue", "AUTOMIX_SETTING_NORMAL"}};
    if (!videoId.empty()) body["videoId"] = videoId;
    if (!playlistId.empty()) body["playlistId"] = playlistId;
    if (!params.empty()) body["params"] = params;
    WatchPage page = parseWatch(send("next", body, ct));
    std::vector<catalog::Track> out = std::move(page.tracks);
    std::unordered_set<std::string> seen;
    for (const auto& t : out) seen.insert(t.id);
    std::unordered_set<std::string> seenCont;
    for (int i = 0; i < 4 && out.size() < max && !page.continuation.empty(); ++i) {
        if (!seenCont.insert(page.continuation).second) break;
        try {
            page = parseWatchContinuation(send("next", body, ct, Lang::Parse, continuationQuery(page.continuation)));
        } catch (const yte::Exceptions::OperationCanceledException&) {
            throw;
        } catch (const std::exception& e) {
            core::Log::warn("ytmusic", std::string("radio continuation failed: ") + e.what());
            break;
        }
        size_t added = 0;
        for (auto& t : page.tracks)
            if (seen.insert(t.id).second) {
                out.push_back(std::move(t));
                ++added;
            }
        if (added == 0) break;
    }
    if (out.size() > max) out.resize(max);
    return out;
}

void trimTo(catalog::SearchResults& r, size_t n) {
    if (r.tracks.size() > n) r.tracks.resize(n);
    if (r.videos.size() > n) r.videos.resize(n);
    if (r.albums.size() > n) r.albums.resize(n);
    if (r.artists.size() > n) r.artists.resize(n);
    if (r.playlists.size() > n) r.playlists.resize(n);
}

} // namespace

void setClient(yte::YoutubeClient c) {
    std::lock_guard lock(clientMutex());
    clientSlot().emplace(std::move(c));
}

void setSignedInCookie(std::string cookieHeader, bool enabled) {
    std::lock_guard lock(clientMutex());
    auto& signedInCookie = signedInCookieSlot();
    if (signedInCookie == cookieHeader && g_signedInCookieEnabled == enabled) {
        if (!cookieHeader.empty()) ::SecureZeroMemory(cookieHeader.data(), cookieHeader.size());
        return;
    }
    if (!signedInCookie.empty()) ::SecureZeroMemory(signedInCookie.data(), signedInCookie.size());
    signedInCookie = std::move(cookieHeader);
    g_signedInCookieEnabled = enabled;
    clientSlot().reset();
}

void setTransport(MusicTransport transport) {
    std::lock_guard lock(clientMutex());
    transportSlot() = std::move(transport);
}

void setDiskCacheDir(const std::filesystem::path& dir) {
    std::lock_guard lock(clientMutex());
    diskCacheDirSlot() = dir;
}

void shutdown() {
    std::unique_lock searchLock(activeSearchMutex());
    g_shuttingDown.store(true, std::memory_order_release);
    for (const auto& cts : activeSearchCts()) {
        if (cts) cts->cancel();
    }
    activeSearchCts().clear();
    activeSearchCv().wait_for(searchLock, std::chrono::milliseconds(2500),
                              [] { return g_activeSearchWorkers.load(std::memory_order_acquire) == 0; });
}

catalog::SearchResults searchQuick(const std::string& query, int limit, const CT& ct) {
    if (g_shuttingDown.load(std::memory_order_acquire)) {
        throw yte::Exceptions::OperationCanceledException();
    }
    const std::string key = "quick|" + std::to_string(limit) + "|" + query;
    if (auto hit = searches().get(key)) return std::move(*hit);
    catalog::SearchResults r = parseSearch(send("search", {{"query", query}}, ct));
    trimTo(r, limit > 0 ? static_cast<size_t>(limit) : 20);
    if (!g_shuttingDown.load(std::memory_order_acquire)) searches().put(key, r);
    return r;
}

SearchBatch searchMore(const std::string& query, SearchKind kind, int offset, int count, const CT& ct) {
    if (g_shuttingDown.load(std::memory_order_acquire)) {
        throw yte::Exceptions::OperationCanceledException();
    }
    const std::string key = std::to_string(static_cast<int>(kind)) + "|" + query;
    KindList l = kindLists().get(key).value_or(KindList{});
    const size_t want = static_cast<size_t>(std::max(0, offset)) + static_cast<size_t>(std::max(1, count));
    for (int guard = 0; guard < 12 && countOf(l.results, kind) < want && !l.done; ++guard) {
        Json r;
        if (!l.started) {
            if (kind == SearchKind::Videos) r = send("search", {{"query", query}}, ct);
            else r = send("search", {{"query", query}, {"params", paramsOf(kind, l.phase)}}, ct);
            l.started = true;
        } else if (!l.continuation.empty()) {
            r = send("search", Json::object(), ct, Lang::Parse, continuationQuery(l.continuation));
        } else if (kind == SearchKind::Playlists && l.phase == 0) {
            l.phase = 1;
            l.started = false;
            continue;
        } else {
            l.done = true;
            break;
        }
        SearchPage page = parseSearchPage(r);
        const size_t before = countOf(l.results, kind);
        appendKind(l.results, page.results, kind);
        l.continuation = page.continuation;
        if (countOf(l.results, kind) == before && l.continuation.empty() &&
            !(kind == SearchKind::Playlists && l.phase == 0))
            l.done = true;
    }
    if (l.continuation.empty() && l.started && !(kind == SearchKind::Playlists && l.phase == 0)) l.done = true;
    kindLists().put(key, l);
    SearchBatch b;
    const size_t from = static_cast<size_t>(std::max(0, offset)), n = static_cast<size_t>(std::max(1, count));
    b.results.tracks = sliceOf(l.results.tracks, from, n);
    b.results.videos = sliceOf(l.results.videos, from, n);
    b.results.albums = sliceOf(l.results.albums, from, n);
    b.results.artists = sliceOf(l.results.artists, from, n);
    b.results.playlists = sliceOf(l.results.playlists, from, n);
    b.hasMore = !l.done || countOf(l.results, kind) > from + n;
    return b;
}

namespace {

struct SearchCoord {
    std::mutex mu;
    std::mutex cbMu;
    std::condition_variable cv;
    std::shared_ptr<yte::CancellationTokenSource> cts = std::make_shared<yte::CancellationTokenSource>();
    std::array<catalog::SearchResults, 4> kindResults{};
    std::array<bool, 4> kindOk{{false, false, false, false}};
    std::array<bool, 4> kindDone{{false, false, false, false}};
    catalog::SearchResults overview;
    bool overviewOk = false;
    bool overviewDone = false;
    int done = 0;
    int succeeded = 0;
    int failed = 0;
    std::exception_ptr firstError;
    std::atomic<bool> closed{false};
};

catalog::SearchResults assembleSearchResults(const SearchCoord& c, const std::array<SearchKind, 4>& kinds, bool finalizing) {
    catalog::SearchResults out;
    if (c.overviewOk) out.videos = c.overview.videos;
    for (std::size_t i = 0; i < 4; ++i) {
        if (c.kindOk[i]) {
            catalog::SearchResults copy = c.kindResults[i];
            appendKind(out, copy, kinds[i]);
        } else if (c.overviewOk && (finalizing || c.kindDone[i])) {
            catalog::SearchResults copy = c.overview;
            appendKind(out, copy, kinds[i]);
        }
    }
    if (c.overviewOk) {
        out.topResult = c.overview.topResult;
        if (!out.topResult.empty()) {
            auto front = [&](auto& list, const auto& from) {
                const auto it = std::find_if(from.begin(), from.end(), [&](const auto& v) { return v.id == out.topResult; });
                if (it == from.end()) return false;
                if (std::none_of(list.begin(), list.end(), [&](const auto& v) { return v.id == out.topResult; }))
                    list.insert(list.begin(), *it);
                return true;
            };
            if (!front(out.artists, c.overview.artists) && !front(out.albums, c.overview.albums) &&
                !front(out.tracks, c.overview.tracks) && !front(out.videos, c.overview.videos) &&
                !front(out.playlists, c.overview.playlists))
                out.topResult.clear();
        }
    }
    return out;
}

bool hasAnyResults(const catalog::SearchResults& r) {
    return !r.tracks.empty() || !r.videos.empty() || !r.albums.empty() || !r.artists.empty() ||
           !r.playlists.empty();
}

} // namespace

catalog::SearchResults search(const std::string& query, int limit, const CT& ct,
                              std::chrono::milliseconds timeout, SearchProgressCallback onPartial) {
    ct.throwIfCancellationRequested();
    if (g_shuttingDown.load(std::memory_order_acquire)) {
        throw yte::Exceptions::OperationCanceledException();
    }
    const std::string key = std::to_string(limit) + "|" + query;
    if (auto hit = searches().get(key)) return std::move(*hit);
    const int n = limit > 0 ? limit : 20;
    constexpr std::array<SearchKind, 4> kinds{SearchKind::Songs, SearchKind::Albums, SearchKind::Artists,
                                              SearchKind::Playlists};

    auto coord = std::make_shared<SearchCoord>();
    {
        constexpr std::size_t kMaxActiveSearches = 2;
        std::lock_guard searchLock(activeSearchMutex());
        if (g_shuttingDown.load(std::memory_order_acquire)) {
            throw yte::Exceptions::OperationCanceledException();
        }
        auto& q = activeSearchCts();
        while (q.size() >= kMaxActiveSearches) {
            if (auto oldest = q.front()) oldest->cancel();
            q.pop_front();
        }
        q.push_back(coord->cts);
    }
    struct ActiveSearchGuard {
        std::shared_ptr<yte::CancellationTokenSource> cts;
        ~ActiveSearchGuard() {
            std::lock_guard searchLock(activeSearchMutex());
            std::erase(activeSearchCts(), cts);
        }
    } activeSearchGuard{coord->cts};
    const CT workerCt = coord->cts->token();
    auto progressCb = std::make_shared<SearchProgressCallback>(std::move(onPartial));

    const auto closeCallbacks = [coord] {
        std::lock_guard cbLock(coord->cbMu);
        coord->closed.store(true, std::memory_order_release);
    };

    const auto maybeNotifyPartial = [coord, kinds, progressCb](bool emit) {
        if (!emit || !*progressCb || coord->closed.load(std::memory_order_acquire)) return;
        std::optional<catalog::SearchResults> snap;
        {
            std::lock_guard lock(coord->mu);
            if (!coord->closed.load(std::memory_order_acquire) && coord->done < 5 && coord->succeeded > 0) {
                auto assembled = assembleSearchResults(*coord, kinds, false);
                if (hasAnyResults(assembled)) snap = std::move(assembled);
            }
        }
        if (!snap) return;
        std::lock_guard cbLock(coord->cbMu);
        if (!coord->closed.load(std::memory_order_acquire)) (*progressCb)(*snap);
    };

    auto spawnWorker = [&](auto fn) {
        {
            std::lock_guard searchLock(activeSearchMutex());
            if (g_shuttingDown.load(std::memory_order_acquire)) {
                throw yte::Exceptions::OperationCanceledException();
            }
            g_activeSearchWorkers.fetch_add(1, std::memory_order_acq_rel);
        }
        try {
            std::thread([f = std::move(fn)]() mutable {
                struct WorkerDone {
                    ~WorkerDone() {
                        if (g_activeSearchWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                            std::lock_guard searchLock(activeSearchMutex());
                            activeSearchCv().notify_all();
                        }
                    }
                } done;
                if (!g_shuttingDown.load(std::memory_order_acquire)) f();
            }).detach();
        } catch (...) {
            if (g_activeSearchWorkers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard searchLock(activeSearchMutex());
                activeSearchCv().notify_all();
            }
            throw;
        }
    };

    try {
        spawnWorker([coord, query, workerCt, maybeNotifyPartial] {
            bool emit = false;
            try {
                auto ov = parseSearch(send("search", {{"query", query}}, workerCt));
                std::lock_guard lock(coord->mu);
                coord->overview = std::move(ov);
                coord->overviewOk = true;
                coord->overviewDone = true;
                ++coord->succeeded;
                ++coord->done;
                emit = coord->done < 5;
            } catch (const yte::Exceptions::OperationCanceledException&) {
                std::lock_guard lock(coord->mu);
                coord->overviewDone = true;
                ++coord->done;
            } catch (const std::exception& e) {
                std::lock_guard lock(coord->mu);
                coord->overviewDone = true;
                ++coord->failed;
                ++coord->done;
                if (!coord->firstError) coord->firstError = std::current_exception();
                core::Log::warn("ytmusic", std::string("unfiltered search failed: ") + e.what());
            }
            coord->cv.notify_all();
            if (!g_shuttingDown.load(std::memory_order_acquire)) maybeNotifyPartial(emit);
        });

        for (std::size_t i = 0; i < kinds.size(); ++i) {
            const SearchKind kind = kinds[i];
            spawnWorker([coord, i, kind, query, n, workerCt, maybeNotifyPartial] {
                bool emit = false;
                try {
                    SearchBatch b = searchMore(query, kind, 0, n, workerCt);
                    std::lock_guard lock(coord->mu);
                    coord->kindResults[i] = std::move(b.results);
                    coord->kindOk[i] = true;
                    coord->kindDone[i] = true;
                    ++coord->succeeded;
                    ++coord->done;
                    emit = coord->done < 5;
                } catch (const yte::Exceptions::OperationCanceledException&) {
                    std::lock_guard lock(coord->mu);
                    coord->kindDone[i] = true;
                    ++coord->done;
                } catch (const std::exception& e) {
                    std::lock_guard lock(coord->mu);
                    coord->kindDone[i] = true;
                    ++coord->failed;
                    ++coord->done;
                    if (!coord->firstError) coord->firstError = std::current_exception();
                    core::Log::warn("ytmusic", "search of kind " + std::to_string(i) + " failed: " + e.what());
                }
                coord->cv.notify_all();
                if (!g_shuttingDown.load(std::memory_order_acquire)) maybeNotifyPartial(emit);
            });
        }
    } catch (...) {
        closeCallbacks();
        coord->cts->cancel();
        throw;
    }

    const bool hasDeadline = timeout.count() > 0;
    const auto deadline = hasDeadline ? (Clock::now() + timeout) : Clock::time_point::max();
    std::unique_lock lock(coord->mu);
    while (coord->done < 5) {
        if (ct.isCancellationRequested()) {
            lock.unlock();
            closeCallbacks();
            coord->cts->cancel();
            ct.throwIfCancellationRequested();
        }
        if (hasDeadline && Clock::now() >= deadline) break;
        const auto step = hasDeadline
            ? (std::min)(40ms, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()))
            : 40ms;
        if (step <= 0ms && hasDeadline) break;
        coord->cv.wait_for(lock, step, [&] { return coord->done >= 5 || ct.isCancellationRequested(); });
    }

    if (ct.isCancellationRequested()) {
        lock.unlock();
        closeCallbacks();
        coord->cts->cancel();
        ct.throwIfCancellationRequested();
    }

    const bool timedOutEarly = coord->done < 5;
    lock.unlock();
    closeCallbacks();
    if (timedOutEarly) coord->cts->cancel();
    lock.lock();

    if (coord->succeeded == 0) {
        if (coord->firstError) std::rethrow_exception(coord->firstError);
        throw ApiError(408, "YouTube Music search timed out. Check your connection and retry.");
    }

    catalog::SearchResults out = assembleSearchResults(*coord, kinds, true);
    if (coord->failed == 0 && coord->done == 5) searches().put(key, out);
    return out;
}

catalog::SearchResults searchKind(const std::string& query, SearchKind kind, const CT& ct) {
    if (kind == SearchKind::Videos) return parseSearch(send("search", {{"query", query}}, ct));
    return parseSearch(send("search", {{"query", query}, {"params", paramsOf(kind, 0)}}, ct));
}

std::vector<catalog::Album> artistReleases(const std::string& id, catalog::ReleaseGroup group, const CT& ct) {
    const ArtistResult a = artistResult(id, ct);
    const BrowseRef& ref = group == catalog::ReleaseGroup::Albums    ? a.allAlbums
                           : group == catalog::ReleaseGroup::Singles ? a.allSingles
                                                                     : BrowseRef{};
    if (ref.empty()) return {};
    const catalog::ArtistRef owner{a.page.artist.id, a.page.artist.name};
    ReleasesPage page = parseReleases(browse(ref.id, ct, ref.params, Lang::Parse, kArtistTtl), owner);
    std::vector<catalog::Album> out = std::move(page.releases);
    std::unordered_set<std::string> seenCont;
    for (int i = 0; i < 10 && !page.continuation.empty(); ++i) {
        if (!seenCont.insert(page.continuation).second) break;
        page = parseReleases(send("browse", Json::object(), ct, Lang::Parse, continuationQuery(page.continuation)), owner);
        const size_t before = out.size();
        for (auto& r : page.releases)
            if (std::none_of(out.begin(), out.end(), [&](const catalog::Album& o) { return o.id == r.id; }))
                out.push_back(std::move(r));
        if (out.size() == before) break;
    }
    if (group == catalog::ReleaseGroup::Singles)
        for (auto& r : out)
            if (r.primaryType == "Album") r.primaryType = "Single";
    return out;
}

catalog::Album album(const std::string& id, const CT& ct) {
    const std::string browseId = rawAlbum(id);
    if (browseId.empty()) throw ApiError(404, "not a YouTube Music album id: " + id);
    if (auto hit = albums().get(browseId)) return std::move(*hit);
    catalog::Album a = parseAlbum(browse(browseId, ct, {}, Lang::Parse, kAlbumTtl), browseId);
    if (a.name.empty()) throw ApiError(404, "YouTube Music has no album " + browseId);
    albums().put(browseId, a);
    return a;
}

catalog::ArtistPage artistPage(const std::string& id, const CT& ct) { return artistResult(id, ct).page; }

PlaylistPage playlist(const std::string& id, const CT& ct) {
    const std::string raw = rawPlaylist(id);
    if (raw.empty()) throw ApiError(404, "not a YouTube Music playlist id: " + id);
    if (auto hit = playlists().get(raw)) return std::move(*hit);
    PlaylistPage p = parsePlaylist(browse("VL" + raw, ct, {}, Lang::Parse, kPlaylistTtl), raw);
    if (p.playlist.name.empty() && p.tracks.empty()) throw ApiError(404, "YouTube Music has no playlist " + raw);
    playlists().put(raw, p);
    return p;
}

PlaylistPage playlistMore(const PlaylistPage& previous, const CT& ct) {
    if (previous.continuation.empty()) return {};
    const Json r = previous.continuationInUrl
                       ? send("browse", Json::object(), ct, Lang::Parse, continuationQuery(previous.continuation))
                       : send("browse", {{"continuation", previous.continuation}}, ct);
    PlaylistPage next = parsePlaylistContinuation(r);
    next.playlist = previous.playlist;
    return next;
}

std::vector<catalog::Track> playlistTracks(const std::string& id, size_t maxTracks, const CT& ct) {
    PlaylistPage page = playlist(id, ct);
    std::vector<catalog::Track> out = page.tracks;
    std::unordered_set<std::string> seen;
    for (const auto& t : out) seen.insert(t.id);
    for (int i = 0; i < 100 && out.size() < maxTracks && !page.continuation.empty(); ++i) {
        page = playlistMore(page, ct);
        size_t added = 0;
        for (auto& t : page.tracks)
            if (seen.insert(t.id).second) {
                out.push_back(std::move(t));
                ++added;
            }
        if (added == 0) break;
    }
    if (out.size() > maxTracks) out.resize(maxTracks);
    return out;
}

std::vector<catalog::Shelf> home(const CT& ct) {
    auto feed = std::async(std::launch::async, [ct] {
        ShelvesPage page = parseShelves(browse("FEmusic_home", ct, {}, Lang::Ui));
        std::vector<catalog::Shelf> out = std::move(page.shelves);
        for (int i = 0; i < 2 && !page.continuation.empty(); ++i) {
            try {
                page = parseShelvesContinuation(
                    send("browse", Json::object(), ct, Lang::Ui, continuationQuery(page.continuation)));
            } catch (const yte::Exceptions::OperationCanceledException&) {
                throw;
            } catch (const std::exception& e) {
                core::Log::warn("ytmusic", std::string("home continuation failed: ") + e.what());
                break;
            }
            for (auto& s : page.shelves) out.push_back(std::move(s));
        }
        return out;
    });
    auto explore =
        std::async(std::launch::async, [ct] { return parseShelves(browse("FEmusic_explore", ct, {}, Lang::Ui)).shelves; });
    auto charts =
        std::async(std::launch::async, [ct] { return parseShelves(browse("FEmusic_charts", ct, {}, Lang::Ui)).shelves; });
    std::vector<catalog::Shelf> out;
    std::exception_ptr firstError;
    int failed = 0;
    std::unordered_set<std::string> titles;
    for (auto* part : {&explore, &feed, &charts}) {
        try {
            for (auto& s : part->get())
                if (titles.insert(s.title).second) out.push_back(std::move(s));
        } catch (const yte::Exceptions::OperationCanceledException&) {
            for (auto* p : {&explore, &feed, &charts})
                if (p->valid()) p->wait();
            throw;
        } catch (const std::exception& e) {
            ++failed;
            if (!firstError) firstError = std::current_exception();
            core::Log::warn("ytmusic", std::string("home part failed: ") + e.what());
        }
    }
    if (failed == 3 && firstError) std::rethrow_exception(firstError);
    return out;
}

std::vector<catalog::Shelf> charts(const CT& ct) {
    return parseShelves(browse("FEmusic_charts", ct, {}, Lang::Ui)).shelves;
}

std::vector<catalog::Shelf> newReleases(const CT& ct) {
    try {
        auto shelves = parseShelves(browse("FEmusic_new_releases_albums", ct, {}, Lang::Ui)).shelves;
        if (!shelves.empty()) return shelves;
    } catch (const yte::Exceptions::OperationCanceledException&) {
        throw;
    } catch (const std::exception&) {}
    return parseShelves(browse("FEmusic_explore", ct, {}, Lang::Ui)).shelves;
}

std::vector<Mood> moods(const CT& ct) {
    return parseMoods(browse("FEmusic_moods_and_genres", ct, {}, Lang::Ui, kMoodsTtl));
}

std::vector<catalog::Shelf> moodShelves(const std::string& params, const CT& ct) {
    return parseShelves(browse("FEmusic_moods_and_genres_category", ct, params, Lang::Ui)).shelves;
}

std::vector<catalog::Track> radio(const std::string& seedId, size_t maxTracks, const CT& ct) {
    if (const std::string video = rawVideo(seedId); !video.empty())
        return watchQueue(video, "RDAMVM" + video, {}, maxTracks, ct);
    std::string firstVideo;
    if (const std::string a = rawAlbum(seedId); !a.empty()) {
        const catalog::Album al = album(seedId, ct);
        if (!al.releaseId.empty()) {
            auto t = watchQueue({}, "RDAMPL" + al.releaseId, {}, maxTracks, ct);
            if (!t.empty()) return t;
        }
        if (!al.tracks.empty()) firstVideo = al.tracks.front().videoId;
    } else if (const std::string ar = rawArtist(seedId); !ar.empty()) {
        const ArtistResult r = artistResult(seedId, ct);
        if (!r.radioPlaylistId.empty()) {
            auto t = watchQueue(r.radioVideoId, r.radioPlaylistId, {}, maxTracks, ct);
            if (!t.empty()) return t;
        }
        if (!r.page.topTracks.empty()) firstVideo = r.page.topTracks.front().videoId;
    } else if (const std::string p = rawPlaylist(seedId); !p.empty()) {
        auto t = watchQueue({}, "RDAMPL" + p, {}, maxTracks, ct);
        if (!t.empty()) return t;
        const PlaylistPage page = playlist(seedId, ct);
        if (!page.tracks.empty()) firstVideo = page.tracks.front().videoId;
    }
    if (firstVideo.empty()) return {};
    return watchQueue(firstVideo, "RDAMVM" + firstVideo, {}, maxTracks, ct);
}

Stats stats() { return {g_requests.load(), g_hits.load(), g_diskHits.load()}; }

void resetStatsForTests() {
    g_requests = 0;
    g_hits = 0;
    g_diskHits = 0;
}

void clearCache() {
    albums().clear();
    artists().clear();
    playlists().clear();
    searches().clear();
    kindLists().clear();
}

void clearDiskCache() {
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(disk::dir(), ec)) std::filesystem::remove(e.path(), ec);
}

uint64_t diskCacheBytes() {
    std::error_code ec;
    uint64_t total = 0;
    for (const auto& e : std::filesystem::directory_iterator(disk::dir(), ec))
        if (e.is_regular_file(ec)) total += e.file_size(ec);
    return total;
}

} // namespace ot::ytm
