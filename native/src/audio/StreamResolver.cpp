#include "audio/StreamResolver.h"

#include "audio/QuickJsEngine.h"
#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/JsonSafe.h"
#include "core/Log.h"
#include "core/Util.h"
#include "core/YtmSync.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/Exceptions.hpp>
#include <YoutubeExplode/Music/TrackMatcher.hpp>
#include <YoutubeExplode/Videos/Streams/StreamInfo.hpp>
#include <YoutubeExplode/Videos/VideoId.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>

#include <nlohmann/json.hpp>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <thread>
#include <unordered_map>

namespace ot::audio {

using nlohmann::json;

namespace {

constexpr auto kFreshStream = std::chrono::minutes(15);
constexpr auto kSessionMinAge = std::chrono::seconds(20);

std::string hexHash(uint64_t value) {
    char buffer[17];
    std::snprintf(buffer, sizeof buffer, "%016llX", static_cast<unsigned long long>(value));
    return buffer;
}

std::string extensionFor(const std::string& mimeType) {
    return mimeType.find("webm") != std::string::npos ? ".webm" : ".m4a";
}

bool isRefusedHttpStatus(int status) { return status == 403 || status == 404 || status == 410; }

std::chrono::system_clock::time_point urlExpiry(const std::string& url) {
    const auto now = std::chrono::system_clock::now();
    auto pos = url.find("expire=");
    if (pos == std::string::npos) return now + std::chrono::hours(5);
    pos += 7;
    long long value = 0;
    while (pos < url.size() && url[pos] >= '0' && url[pos] <= '9') value = value * 10 + (url[pos++] - '0');
    if (value <= 0) return now + std::chrono::hours(5);
    return std::chrono::system_clock::time_point(std::chrono::seconds(value)) - std::chrono::minutes(10);
}

// Probe 1 KB from the middle of the googlevideo stream (exact MatchService strategy): catches immediate 403/404/410
// rejections up front so the caller can renew the YouTube session before handing the URL to the audio decoder.
int probeStreamUrl(const std::string& url, int64_t length) {
    const int64_t at = length > 8192 ? length / 2 : 0;
    const std::string sep = url.find('?') == std::string::npos ? "?" : "&";
    const std::string probeUrl = url + sep + "range=" + std::to_string(at) + "-" + std::to_string(at + 1023);
    const std::vector<std::pair<std::string, std::string>> headers{
        {"User-Agent",
         "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 "
         "Safari/537.36"},
    };
    const auto response = ot::core::HttpClient::get().get(probeUrl, headers);
    return response.status;
}

class CancellationBridge {
public:
    explicit CancellationBridge(const std::atomic<bool>* cancellation) : cancellation_(cancellation) {
        if (cancellation_) {
            watcher_ = std::thread([this] {
                while (!stop_.load(std::memory_order_relaxed)) {
                    if (cancellation_->load(std::memory_order_relaxed)) {
                        source_.cancel();
                        return;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            });
        }
    }

    ~CancellationBridge() {
        stop_.store(true, std::memory_order_relaxed);
        if (watcher_.joinable()) watcher_.join();
    }

    YoutubeExplode::CancellationToken token() const { return source_.token(); }

private:
    const std::atomic<bool>* cancellation_ = nullptr;
    std::atomic<bool> stop_{false};
    YoutubeExplode::CancellationTokenSource source_;
    std::thread watcher_;
};

std::string pinnedVideoIdFor(const TrackResolveRequest& req) {
    if (auto id = StreamResolver::normalizeVideoId(req.videoId)) return *id;
    if (req.trackId.size() == 14 && req.trackId.rfind("yt:", 0) == 0) {
        if (auto id = StreamResolver::normalizeVideoId(req.trackId.substr(3))) return *id;
    }
    return {};
}

YoutubeExplode::Music::TrackQuery toTrackQuery(const TrackResolveRequest& req) {
    YoutubeExplode::Music::TrackQuery query;
    query.title = req.title;
    if (!req.artist.empty()) query.artists.push_back(req.artist);
    query.album = req.album;
    if (req.durationMs > 0) query.duration = std::chrono::milliseconds(req.durationMs);
    return query;
}

fs::path matchesFilePath() {
    std::error_code ec;
    const auto& paths = ot::core::AppPaths::get();
    if (paths.matches.has_parent_path()) fs::create_directories(paths.matches.parent_path(), ec);
    return paths.matches;
}

} // namespace

// ---- AudioCacheStore ------------------------------------------------------------------------------

AudioCacheStore::AudioCacheStore(fs::path directory) : _directory(std::move(directory)) {
    std::error_code ec;
    fs::create_directories(_directory, ec);
    load();
}

fs::path AudioCacheStore::indexPathFor(const fs::path& directory) { return directory / "index.json"; }

std::vector<CacheRecord> AudioCacheStore::records() const {
    std::lock_guard lock(_mutex);
    return _records;
}

bool AudioCacheStore::load() {
    _records.clear();
    const auto text = ot::core::readFileUtf8(indexPathFor(_directory));
    if (!text) return false;

    const json parsed = json::parse(*text, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return false;

    const auto entries = parsed.find("entries");
    if (entries == parsed.end() || !entries->is_array()) return false;

    for (const auto& item : *entries) {
        if (!item.is_object()) continue;
        CacheRecord record;
        record.key = ot::core::jsonStr(item, "key");
        record.fileName = ot::core::jsonStr(item, "fileName");
        record.itag = ot::core::jsonInt(item, "itag");
        record.bytes = ot::core::jsonInt64(item, "bytes");
        record.fnv1a64 = ot::core::jsonStr(item, "fnv1a64");
        record.createdMs = ot::core::jsonInt64(item, "createdMs");
        record.usedMs = ot::core::jsonInt64(item, "usedMs");
        if (!record.key.empty() && !record.fileName.empty()) _records.push_back(std::move(record));
    }
    return true;
}

bool AudioCacheStore::save() const {
    json entries = json::array();
    for (const auto& record : _records) {
        entries.push_back({{"key", record.key},
                           {"fileName", record.fileName},
                           {"itag", record.itag},
                           {"bytes", record.bytes},
                           {"fnv1a64", record.fnv1a64},
                           {"createdMs", record.createdMs},
                           {"usedMs", record.usedMs}});
    }
    json document = {{"version", 1}, {"entries", entries}};
    return ot::core::writeFileUtf8(indexPathFor(_directory), document.dump(2), /*withBom=*/true);
}

const CacheRecord* AudioCacheStore::find(std::string_view key) const {
    for (const auto& record : _records) {
        if (record.key == key) return &record;
    }
    return nullptr;
}

void AudioCacheStore::upsert(CacheRecord record) {
    for (auto& existing : _records) {
        if (existing.key == record.key) {
            existing = std::move(record);
            return;
        }
    }
    _records.push_back(std::move(record));
}

std::optional<fs::path> AudioCacheStore::tryGet(std::string_view videoId, int itag) {
    std::lock_guard lock(_mutex);
    const CacheRecord* record = find(AudioCache::makeKey(videoId, itag));
    if (!record) return std::nullopt;

    const fs::path file = _directory / record->fileName;
    std::error_code ec;
    if (!fs::exists(file, ec)) return std::nullopt;

    const int64_t size = static_cast<int64_t>(fs::file_size(file, ec));
    if (ec || size != record->bytes) return std::nullopt;

    if (!record->fnv1a64.empty() && hexHash(AudioCache::sampledFnv1a64(file)) != record->fnv1a64) return std::nullopt;

    for (auto& mutableRecord : _records) {
        if (mutableRecord.key == record->key) mutableRecord.usedMs = ot::core::nowUnixMs();
    }
    save();
    return file;
}

std::optional<fs::path> AudioCacheStore::tryGetAny(std::string_view videoId, bool allowWebm) {
    static constexpr int kWebmOrder[] = {251, 250, 249};
    static constexpr int kM4aOrder[] = {140, 139, 141, 774, 18};
    if (allowWebm) {
        for (int itag : kWebmOrder) {
            if (auto hit = tryGet(videoId, itag)) return hit;
        }
    }
    for (int itag : kM4aOrder) {
        if (auto hit = tryGet(videoId, itag)) return hit;
    }
    return std::nullopt;
}

bool AudioCacheStore::removeAny(std::string_view videoId) {
    std::lock_guard lock(_mutex);
    const std::string prefix = std::string(videoId) + ":";
    std::vector<fs::path> filesToRemove;
    const auto oldCount = _records.size();
    std::erase_if(_records, [&](const CacheRecord& r) {
        if (r.key.rfind(prefix, 0) != 0) return false;
        if (!r.fileName.empty()) filesToRemove.push_back(_directory / fs::path(r.fileName));
        return true;
    });
    std::error_code ec;
    for (const auto& f : filesToRemove) fs::remove(f, ec);
    const bool removed = _records.size() != oldCount || !filesToRemove.empty();
    if (_records.size() != oldCount) save();
    return removed;
}

void AudioCacheStore::setMaxBytes(uint64_t maxBytes) {
    std::lock_guard lock(_mutex);
    _maxBytes = maxBytes;
    if (_maxBytes > 0 && evictLocked()) save();
}

uint64_t AudioCacheStore::maxBytes() const {
    std::lock_guard lock(_mutex);
    return _maxBytes;
}

bool AudioCacheStore::evictLocked() {
    if (_maxBytes == 0) return false;
    uint64_t total = 0;
    for (const auto& r : _records) {
        if (r.bytes > 0) total += static_cast<uint64_t>(r.bytes);
    }
    if (total <= _maxBytes) return false;
    std::vector<std::size_t> order(_records.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (_records[a].usedMs != _records[b].usedMs) return _records[a].usedMs < _records[b].usedMs;
        return _records[a].createdMs < _records[b].createdMs;
    });
    std::vector<bool> drop(_records.size(), false);
    std::error_code ec;
    for (std::size_t idx : order) {
        if (total <= _maxBytes) break;
        const auto& r = _records[idx];
        drop[idx] = true;
        if (!r.fileName.empty()) fs::remove(_directory / fs::path(ot::core::toWide(r.fileName)), ec);
        if (r.bytes > 0) {
            const uint64_t sz = static_cast<uint64_t>(r.bytes);
            total = (total > sz) ? (total - sz) : 0;
        }
    }
    std::vector<CacheRecord> kept;
    kept.reserve(_records.size());
    for (std::size_t i = 0; i < _records.size(); ++i) {
        if (!drop[i]) kept.push_back(std::move(_records[i]));
    }
    if (kept.size() != _records.size()) {
        _records = std::move(kept);
        return true;
    }
    return false;
}

bool AudioCacheStore::put(std::string_view videoId, int itag, const fs::path& file, std::string* error) {
    std::lock_guard lock(_mutex);
    std::error_code ec;
    const int64_t size = static_cast<int64_t>(fs::file_size(file, ec));
    if (ec || size <= 0) {
        if (error) *error = "downloaded file is empty";
        return false;
    }
    if (!AudioCache::hasFreeSpace(_directory, AudioCache::kMinFreeDiskBytes)) {
        if (error) *error = "less than 1 GiB free in the audio cache";
        return false;
    }

    CacheRecord record;
    record.key = AudioCache::makeKey(videoId, itag);
    record.fileName = file.filename().string();
    record.itag = itag;
    record.bytes = size;
    record.fnv1a64 = hexHash(AudioCache::sampledFnv1a64(file));
    record.createdMs = ot::core::nowUnixMs();
    record.usedMs = record.createdMs;
    upsert(std::move(record));
    (void)evictLocked();
    save();
    return true;
}

bool AudioCacheStore::storeBytes(std::string_view videoId, int itag, std::string_view extension, const uint8_t* data,
                                 int64_t length, std::string* error) {
    if (!data || length <= 0 || videoId.empty() || itag <= 0) {
        if (error) *error = "invalid cache payload";
        return false;
    }
    {
        std::lock_guard lock(_mutex);
        if (!AudioCache::hasFreeSpace(_directory, AudioCache::kMinFreeDiskBytes)) {
            if (error) *error = "less than 1 GiB free in the audio cache";
            return false;
        }
    }
    const fs::path target = _directory / AudioCache::fileNameFor(videoId, itag, extension);
    std::error_code ec;
    if (fs::exists(target, ec)) {
        if (tryGet(videoId, itag)) return true;
    }
    const fs::path partial = target.wstring() + L".part";
    {
        std::ofstream out(partial, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "could not open temporary cache file";
            return false;
        }
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(length));
        if (!out.good()) {
            out.close();
            fs::remove(partial, ec);
            if (error) *error = "could not write audio cache file";
            return false;
        }
    }
    if (!::MoveFileExW(partial.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(partial, ec);
        if (error) *error = "could not finalize cached audio file";
        return false;
    }
    return put(videoId, itag, target, error);
}

// ---- StreamResolver -------------------------------------------------------------------------------

namespace {

struct CachedStreamEntry {
    ResolvedAudioStream stream;
    std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> streamInfo;
    std::chrono::system_clock::time_point expires{};
    std::chrono::system_clock::time_point fetched{};
};

struct PersistedMatch {
    std::string videoId;
    std::string title;
    std::string artist;
    double score = 0.0;
    bool pinned = false;
};

struct SignedInCookieState {
    std::mutex mutex;
    std::string cookie;
    bool enabled = false;

    std::optional<YoutubeExplode::Http::Headers> headersFor(const std::string& origin) {
        std::string cookieCopy;
        {
            std::lock_guard lock(mutex);
            if (!enabled || cookie.empty()) return std::nullopt;
            cookieCopy = cookie;
        }
        const auto sapisid = ot::core::extractSapisidFromCookie(cookieCopy);
        if (!sapisid) return std::nullopt;
        YoutubeExplode::Http::Headers h;
        h.push_back({"Cookie", cookieCopy});
        h.push_back({"Authorization", ot::core::buildSapisidHashHeader(*sapisid, ot::core::nowUnixSeconds(), origin)});
        h.push_back({"Origin", origin});
        return h;
    }

    bool active() {
        std::lock_guard lock(mutex);
        return enabled && ot::core::extractSapisidFromCookie(cookie).has_value();
    }
};

YoutubeExplode::YoutubeClient makeClient(const std::shared_ptr<QuickJsEngine>& jsEngine,
                                         const std::shared_ptr<SignedInCookieState>& signedIn) {
    YoutubeExplode::YoutubeClientOptions opts;
    opts.jsEngine = jsEngine;
    if (signedIn) {
        opts.signedInHeaders = [signedIn](const std::string& origin) {
            return signedIn->headersFor(origin);
        };
        opts.onSignedInFallback = [](const std::string& videoId, const std::string& why) {
            ot::core::Log::warn("StreamResolver", "signed-in manifest fallback for " + videoId + ": " + why);
        };
    }
    return YoutubeExplode::YoutubeClient(opts);
}

} // namespace

struct StreamResolver::Impl {
    std::shared_ptr<QuickJsEngine> jsEngine = std::make_shared<QuickJsEngine>();
    std::shared_ptr<SignedInCookieState> signedIn = std::make_shared<SignedInCookieState>();
    YoutubeExplode::YoutubeClient client{makeClient(jsEngine, signedIn)};
    std::mutex sessionMutex;
    std::chrono::system_clock::time_point sessionStarted{}; // Epoch so initial HTTP 403 can renew immediately.

    std::mutex stateMutex;
    std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> last;
    std::unordered_map<std::string, CachedStreamEntry> streamCache;
    std::unordered_map<std::string, PersistedMatch> matchCache;
    bool matchesLoaded = false;

    void loadMatchesLocked() {
        if (matchesLoaded) return;
        matchesLoaded = true;
        const auto text = ot::core::readFileUtf8(matchesFilePath());
        if (!text) return;
        const json parsed = json::parse(*text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return;
        for (const auto& [id, v] : parsed.items()) {
            if (!v.is_object()) continue;
            PersistedMatch m;
            m.videoId = ot::core::jsonStr(v, "v");
            m.title = ot::core::jsonStr(v, "t");
            m.artist = ot::core::jsonStr(v, "c");
            m.score = ot::core::jsonDouble(v, "s");
            m.pinned = ot::core::jsonBool(v, "p");
            if (!m.videoId.empty()) matchCache.emplace(id, std::move(m));
        }
    }

    void saveMatchesLocked() const {
        json root = json::object();
        for (const auto& [id, m] : matchCache) {
            json obj = {{"v", m.videoId}, {"t", m.title}, {"c", m.artist}, {"s", m.score}};
            if (m.pinned) obj["p"] = true;
            root[id] = std::move(obj);
        }
        ot::core::writeFileUtf8(matchesFilePath(), root.dump(), false);
    }

    bool renewSession(std::chrono::system_clock::time_point failedAt, const std::string& reason) {
        std::lock_guard lock(sessionMutex);
        const auto now = std::chrono::system_clock::now();
        if (sessionStarted > failedAt) return true;
        if (now - sessionStarted < kSessionMinAge) return false;
        client.resetSession();
        sessionStarted = now;
        ot::core::Log::warn("StreamResolver", reason + ": reset YouTube session");
        return true;
    }

    ResolvedAudioStream pickStreamOnce(const std::string& id, bool highQuality, bool allowWebm,
                                       const YoutubeExplode::CancellationToken& ct,
                                       std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo>* pickedOut = nullptr) {
        ResolvedAudioStream result;
        const auto manifest = client.videos().streams().getManifest(YoutubeExplode::Videos::VideoId(id), ct);

        auto audioStreams = manifest.getAudioOnlyStreams();
        std::erase_if(audioStreams, [](const auto& s) {
            return !s || s->isAudioLanguageDefault().value_or(true) == false;
        });
        if (std::any_of(audioStreams.begin(), audioStreams.end(), [](const auto& s) { return !s->isDrc(); })) {
            std::erase_if(audioStreams, [](const auto& s) { return s->isDrc(); });
        }

        std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> chosen;
        if (allowWebm) {
            static constexpr int kMaxPreference[] = {774, 141, 251, 250, 249, 140, 139};
            static constexpr int kHighPreference[] = {251, 250, 249, 140, 139};
            static constexpr int kNormalPreference[] = {140, 251, 139, 250, 249};
            const bool maxActive = highQuality && signedIn && signedIn->active();
            const int* pref = maxActive ? kMaxPreference : (highQuality ? kHighPreference : kNormalPreference);
            const size_t prefCount = maxActive ? std::size(kMaxPreference)
                                               : (highQuality ? std::size(kHighPreference) : std::size(kNormalPreference));
            for (size_t i = 0; i < prefCount && !chosen; ++i) {
                for (const auto& s : audioStreams) {
                    if (s && s->itag() == pref[i]) {
                        chosen = s;
                        break;
                    }
                }
            }
        } else {
            // MP4 / AAC fallback when WebM could not be decoded.
            static constexpr int kMp4Preference[] = {141, 774, 140, 139};
            for (int itag : kMp4Preference) {
                for (const auto& s : audioStreams) {
                    if (s && s->container().name() == "mp4" && s->itag() == itag) {
                        chosen = s;
                        break;
                    }
                }
                if (chosen) break;
            }
            if (!chosen) {
                for (const auto& s : audioStreams) {
                    if (s && s->container().name() == "mp4") {
                        chosen = s;
                        break;
                    }
                }
            }
        }
        if (!chosen && !audioStreams.empty()) {
            for (const auto& s : audioStreams) {
                if (!allowWebm && s->container().name() == "webm") continue;
                if (!chosen || s->bitrate() > chosen->bitrate()) chosen = s;
            }
        }
        if (!chosen) {
            for (const auto& s : manifest.getMuxedStreams()) {
                if (s && s->container().name() == "mp4" && (!chosen || s->bitrate() > chosen->bitrate())) chosen = s;
            }
        }
        if (!chosen) {
            result.error = "no playable audio stream in the manifest";
            return result;
        }

        if (pickedOut) *pickedOut = chosen;
        {
            std::lock_guard lock(stateMutex);
            last = chosen;
        }
        result.ok = true;
        result.videoId = id;
        result.url = chosen->url();
        result.mimeType = chosen->mimeType();
        result.extension = extensionFor(result.mimeType);
        result.itag = chosen->itag();
        result.sizeBytes = static_cast<int64_t>(chosen->size().bytes());
        if (const auto* audio = dynamic_cast<const YoutubeExplode::Videos::Streams::IAudioStreamInfo*>(chosen.get())) {
            result.audioCodec = audio->audioCodec();
            if (const auto rate = audio->audioSampleRate()) result.sampleRate = *rate;
            if (const auto channels = audio->audioChannels()) result.channels = *channels;
            if (const auto loudness = audio->loudnessDb()) {
                result.hasLoudness = true;
                result.loudnessDb = *loudness;
            }
            result.drc = audio->isDrc();
        }
        return result;
    }
};

StreamResolver::StreamResolver() : _impl(std::make_unique<Impl>()) {}
StreamResolver::~StreamResolver() = default;

std::optional<std::string> StreamResolver::normalizeVideoId(std::string_view videoIdOrUrl) {
    const auto id = YoutubeExplode::Videos::VideoId::tryParse(std::string(videoIdOrUrl));
    if (!id) return std::nullopt;
    return id->value();
}

void StreamResolver::forgetStream(std::string_view videoId) {
    const std::string prefix = std::string(videoId) + "|";
    std::lock_guard lock(_impl->stateMutex);
    std::erase_if(_impl->streamCache, [&](const auto& kv) { return kv.first.rfind(prefix, 0) == 0; });
}

void StreamResolver::resetSession() {
    std::lock_guard lock(_impl->sessionMutex);
    _impl->client.resetSession();
    _impl->sessionStarted = std::chrono::system_clock::now();
}

void StreamResolver::setSignedInCookie(std::string cookieHeader, bool enabled) {
    {
        std::lock_guard lock(_impl->signedIn->mutex);
        _impl->signedIn->cookie = std::move(cookieHeader);
        _impl->signedIn->enabled = enabled;
    }
    std::lock_guard lock(_impl->stateMutex);
    _impl->streamCache.clear();
}

std::optional<ResolvedVideoInfo> StreamResolver::videoInfo(std::string_view videoIdOrUrl, std::string* error,
                                                           const std::atomic<bool>* cancellation) {
    const auto fail = [error](std::string message) -> std::optional<ResolvedVideoInfo> {
        if (error) *error = std::move(message);
        return std::nullopt;
    };
    const auto id = normalizeVideoId(videoIdOrUrl);
    if (!id) return fail("invalid YouTube video ID or URL");
    if (cancellation && cancellation->load(std::memory_order_relaxed)) return fail("cancelled");

    CancellationBridge bridge(cancellation);
    try {
        const auto video = _impl->client.videos().get(YoutubeExplode::Videos::VideoId(*id), bridge.token());
        ResolvedVideoInfo info;
        info.videoId = *id;
        info.title = video.title();
        info.artist = video.author().channelTitle();
        if (video.duration()) info.durationMs = video.duration()->count();
        return info;
    } catch (const std::exception& ex) {
        return fail(cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what());
    }
}

ResolvedAudioStream StreamResolver::resolve(std::string_view videoId, bool highQuality,
                                            const std::atomic<bool>* cancellation) {
    return resolveStream(videoId, highQuality, /*allowWebm=*/true, /*bypassCache=*/false, cancellation);
}

ResolvedAudioStream StreamResolver::resolveStream(std::string_view videoId, bool highQuality, bool allowWebm,
                                                  bool bypassCache, const std::atomic<bool>* cancellation) {
    ResolvedAudioStream result;
    const auto id = normalizeVideoId(videoId);
    if (!id) {
        result.error = "invalid YouTube video ID or URL";
        return result;
    }
    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        result.error = "cancelled";
        return result;
    }

    const std::string key = *id + (allowWebm ? "|w" : "|m") + (highQuality ? "h" : "n");
    const auto now = std::chrono::system_clock::now();
    bool failedFresh = false;
    std::chrono::system_clock::time_point failedFetched{};
    {
        std::lock_guard lock(_impl->stateMutex);
        if (auto it = _impl->streamCache.find(key); it != _impl->streamCache.end()) {
            if (!bypassCache && it->second.expires > now) {
                if (it->second.streamInfo) _impl->last = it->second.streamInfo;
                return it->second.stream;
            }
            failedFresh = bypassCache && (now - it->second.fetched < kFreshStream);
            failedFetched = it->second.fetched;
        }
    }
    if (failedFresh) {
        _impl->renewSession(failedFetched, "fresh stream failed in engine for " + *id);
    }

    CancellationBridge bridge(cancellation);
    try {
        bool effectiveAllowWebm = allowWebm;
        bool renewed = false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            bridge.token().throwIfCancellationRequested();
            const auto started = std::chrono::system_clock::now();
            std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> streamInfo;
            ResolvedAudioStream picked =
                _impl->pickStreamOnce(*id, highQuality, effectiveAllowWebm, bridge.token(), &streamInfo);
            if (!picked.ok) {
                ot::core::Log::warn("StreamResolver",
                                    "pickStreamOnce failed for " + *id +
                                        (effectiveAllowWebm ? " (webm): " : " (m4a): ") + picked.error);
                if (effectiveAllowWebm) {
                    effectiveAllowWebm = false;
                    continue;
                }
                return picked;
            }

            const int status = probeStreamUrl(picked.url, picked.sizeBytes);
            if (!isRefusedHttpStatus(status)) {
                std::lock_guard lock(_impl->stateMutex);
                if (_impl->streamCache.size() > 256) _impl->streamCache.clear();
                _impl->streamCache[key] = CachedStreamEntry{picked, streamInfo, urlExpiry(picked.url), started};
                return picked;
            }

            const std::string why =
                "YouTube refused stream URL for " + *id + " (HTTP " + std::to_string(status) + ", itag " +
                std::to_string(picked.itag) + ")";
            if (!renewed && _impl->renewSession(started, why)) {
                renewed = true;
                continue;
            }
            if (effectiveAllowWebm) {
                ot::core::Log::warn("StreamResolver", why + "; retrying non-WebM stream");
                effectiveAllowWebm = false;
                continue;
            }
            ot::core::Log::warn("StreamResolver", why);
            picked.ok = false;
            picked.error = why;
            return picked;
        }
        result.error = "could not resolve stream URL for " + *id;
        return result;
    } catch (const std::exception& ex) {
        result.error = cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what();
        return result;
    }
}

ResolvedAudioStream StreamResolver::resolveTrack(const TrackResolveRequest& request, bool highQuality, bool allowWebm,
                                                 bool bypassCache, const std::atomic<bool>* cancellation) {
    ResolvedAudioStream result;
    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        result.error = "cancelled";
        return result;
    }

    const std::string pinned = pinnedVideoIdFor(request);
    if (!pinned.empty()) {
        auto stream = resolveStream(pinned, highQuality, allowWebm, bypassCache, cancellation);
        stream.matchedTitle = request.title;
        stream.matchedArtist = request.artist;
        return stream;
    }

    std::optional<PersistedMatch> cached;
    std::optional<std::string> pinnedId;
    if (!request.trackId.empty()) {
        std::lock_guard lock(_impl->stateMutex);
        _impl->loadMatchesLocked();
        if (auto it = _impl->matchCache.find(request.trackId); it != _impl->matchCache.end()) {
            cached = it->second;
            if (it->second.pinned) pinnedId = it->second.videoId;
        }
    }
    if (pinnedId && !pinnedId->empty()) {
        auto stream = resolveStream(*pinnedId, highQuality, allowWebm, bypassCache, cancellation);
        if (stream.ok) {
            stream.matchedTitle = cached ? cached->title : request.title;
            stream.matchedArtist = cached ? cached->artist : request.artist;
            return stream;
        }
    }

    std::string failedId;
    std::string lastError;
    if (cached) {
        auto stream = resolveStream(cached->videoId, highQuality, allowWebm, bypassCache, cancellation);
        if (stream.ok) {
            stream.matchedTitle = cached->title;
            stream.matchedArtist = cached->artist;
            return stream;
        }
        if (cancellation && cancellation->load(std::memory_order_relaxed)) return stream;
        failedId = cached->videoId;
        lastError = stream.error;
    }

    if (request.title.empty()) {
        result.error = lastError.empty() ? "track has no videoId or title to match" : lastError;
        return result;
    }

    CancellationBridge bridge(cancellation);
    try {
        const YoutubeExplode::Music::TrackMatcherOptions options;
        const auto query = toTrackQuery(request);
        const auto found = YoutubeExplode::Music::TrackMatcher(_impl->client, options).find(query, bridge.token());
        if (!found) {
            result.error = lastError.empty() ? ("No YouTube match for \"" + request.title + "\"") : lastError;
            return result;
        }

        std::vector<const YoutubeExplode::Music::TrackCandidate*> candidates;
        auto pushCandidate = [&](const YoutubeExplode::Music::TrackCandidate& c) {
            if (c.score >= options.minimumScore && c.video.id().value() != failedId) candidates.push_back(&c);
        };
        pushCandidate(found->best);
        for (const auto& alt : found->alternatives) pushCandidate(alt);

        for (const auto* candidate : candidates) {
            bridge.token().throwIfCancellationRequested();
            const std::string vid = candidate->video.id().value();
            auto stream = resolveStream(vid, highQuality, allowWebm, false, cancellation);
            if (stream.ok) {
                stream.matchedTitle = candidate->video.title();
                stream.matchedArtist = candidate->video.author().channelTitle();
                if (!request.trackId.empty()) {
                    std::lock_guard lock(_impl->stateMutex);
                    _impl->loadMatchesLocked();
                    _impl->matchCache[request.trackId] = PersistedMatch{
                        vid, stream.matchedTitle, stream.matchedArtist, candidate->score};
                    _impl->saveMatchesLocked();
                }
                return stream;
            }
            if (cancellation && cancellation->load(std::memory_order_relaxed)) return stream;
            lastError = stream.error;
        }
        result.error = lastError.empty() ? ("No playable YouTube match for \"" + request.title + "\"") : lastError;
        return result;
    } catch (const std::exception& ex) {
        result.error = cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what();
        return result;
    }
}

std::optional<fs::path> StreamResolver::fetchToCache(std::string_view videoId, bool highQuality, std::string* error,
                                                     int* resolvedItag, AudioCacheStore* cache,
                                                     const std::atomic<bool>* cancellation,
                                                     const std::function<void(double)>& onProgress) {
    const auto& paths = ot::core::AppPaths::get();
    std::unique_ptr<AudioCacheStore> ownedStore;
    if (!cache) {
        ownedStore = std::make_unique<AudioCacheStore>(paths.audioCache);
        cache = ownedStore.get();
    }
    const auto id = normalizeVideoId(videoId);
    if (!id) {
        if (error) *error = "invalid YouTube video ID or URL";
        return std::nullopt;
    }

    const ResolvedAudioStream resolved = resolve(*id, highQuality, cancellation);
    if (!resolved.ok) {
        if (error) *error = resolved.error;
        return std::nullopt;
    }
    if (resolvedItag) *resolvedItag = resolved.itag;
    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        if (error) *error = "cancelled";
        return std::nullopt;
    }

    if (const auto cached = cache->tryGet(*id, resolved.itag)) {
        if (onProgress) onProgress(1.0);
        ot::core::Log::info("AudioCache", "reused cached stream for " + *id);
        return cached;
    }

    const fs::path target = cache->directory() / AudioCache::fileNameFor(*id, resolved.itag, resolved.extension);
    const fs::path partial = target.wstring() + L".part";

    std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> streamObj;
    {
        std::lock_guard lock(_impl->stateMutex);
        streamObj = _impl->last;
    }
    if (!streamObj) {
        const ResolvedAudioStream fresh = resolveStream(*id, highQuality, true, true, cancellation);
        if (!fresh.ok) {
            if (error) *error = fresh.error;
            return std::nullopt;
        }
        std::lock_guard lock(_impl->stateMutex);
        streamObj = _impl->last;
    }
    if (!streamObj) {
        if (error) *error = "resolved stream metadata missing";
        return std::nullopt;
    }

    try {
        CancellationBridge bridge(cancellation);
        _impl->client.videos().streams().download(*streamObj, partial.string(), onProgress, bridge.token());
    } catch (const std::exception& ex) {
        std::error_code ec;
        fs::remove(partial, ec);
        if (error) *error = cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what();
        return std::nullopt;
    }

    if (cancellation && cancellation->load(std::memory_order_relaxed)) {
        std::error_code ec;
        fs::remove(partial, ec);
        if (error) *error = "cancelled";
        return std::nullopt;
    }

    std::error_code ec;
    fs::rename(partial, target, ec);
    if (ec) {
        fs::remove(partial, ec);
        if (error) *error = "could not move the download into place";
        return std::nullopt;
    }

    if (!cache->put(*id, resolved.itag, target, error)) return std::nullopt;
    ot::core::Log::info("AudioCache", "cached " + target.filename().string());
    return target;
}

std::vector<MatchCandidate> StreamResolver::findCandidates(const TrackResolveRequest& request,
                                                           std::size_t maxResults, std::string* error,
                                                           const std::atomic<bool>* cancellation) {
    std::vector<MatchCandidate> out;
    if (request.title.empty() && request.artist.empty()) {
        if (error) *error = "No search query provided";
        return out;
    }
    if (maxResults == 0) maxResults = 6;
    std::optional<std::string> pinnedId;
    if (!request.trackId.empty()) pinnedId = pinnedMatchId(request.trackId);

    CancellationBridge bridge(cancellation);
    try {
        const YoutubeExplode::Music::TrackMatcherOptions options;
        const auto query = toTrackQuery(request);
        const auto found = YoutubeExplode::Music::TrackMatcher(_impl->client, options).find(query, bridge.token());
        if (found) {
            auto push = [&](const YoutubeExplode::Music::TrackCandidate& c) {
                const std::string vid = c.video.id().value();
                if (vid.empty()) return;
                for (const auto& existing : out) if (existing.videoId == vid) return;
                MatchCandidate mc;
                mc.videoId = vid;
                mc.title = c.video.title();
                mc.channel = c.video.author().channelTitle();
                if (c.video.duration()) {
                    mc.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(*c.video.duration()).count();
                }
                mc.score = c.score;
                mc.pinned = pinnedId && *pinnedId == vid;
                out.push_back(std::move(mc));
            };
            push(found->best);
            for (const auto& alt : found->alternatives) {
                if (out.size() >= maxResults) break;
                push(alt);
            }
        }
        // Sort pinned candidate first while preserving ranked order otherwise.
        std::stable_sort(out.begin(), out.end(), [](const MatchCandidate& a, const MatchCandidate& b) {
            if (a.pinned != b.pinned) return a.pinned;
            return a.score > b.score;
        });
        if (out.size() > maxResults) out.resize(maxResults);
    } catch (const std::exception& ex) {
        if (error) *error = cancellation && cancellation->load(std::memory_order_relaxed) ? "cancelled" : ex.what();
    }
    return out;
}

void StreamResolver::pinMatch(std::string_view trackId, std::string_view videoId, std::string_view title,
                              std::string_view artist) {
    if (trackId.empty()) return;
    const auto normalized = normalizeVideoId(videoId);
    if (!normalized) return;
    std::lock_guard lock(_impl->stateMutex);
    _impl->loadMatchesLocked();
    _impl->matchCache[std::string(trackId)] = PersistedMatch{
        *normalized, std::string(title), std::string(artist), 1.0, /*pinned=*/true};
    _impl->saveMatchesLocked();
}

bool StreamResolver::unpinMatch(std::string_view trackId) {
    if (trackId.empty()) return false;
    std::lock_guard lock(_impl->stateMutex);
    _impl->loadMatchesLocked();
    const bool erased = _impl->matchCache.erase(std::string(trackId)) > 0;
    if (erased) _impl->saveMatchesLocked();
    return erased;
}

std::optional<std::string> StreamResolver::pinnedMatchId(std::string_view trackId) {
    if (trackId.empty()) return std::nullopt;
    std::lock_guard lock(_impl->stateMutex);
    _impl->loadMatchesLocked();
    if (const auto it = _impl->matchCache.find(std::string(trackId)); it != _impl->matchCache.end()) {
        return it->second.videoId;
    }
    return std::nullopt;
}

} // namespace ot::audio
