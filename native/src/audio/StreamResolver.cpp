#include "audio/StreamResolver.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>
#include <YoutubeExplode/Videos/VideoId.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>

namespace ot::audio {

using nlohmann::json;

namespace {

std::string hexHash(uint64_t value) {
    char buffer[17];
    std::snprintf(buffer, sizeof buffer, "%016llX", static_cast<unsigned long long>(value));
    return buffer;
}

std::string extensionFor(const std::string& mimeType) {
    return mimeType.find("webm") != std::string::npos ? ".webm" : ".m4a";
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

} // namespace

// ---- AudioCacheStore ------------------------------------------------------------------------------

AudioCacheStore::AudioCacheStore(fs::path directory) : _directory(std::move(directory)) {
    std::error_code ec;
    fs::create_directories(_directory, ec);
    load();
}

fs::path AudioCacheStore::indexPathFor(const fs::path& directory) { return directory / "index.json"; }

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
        record.key = item.value("key", std::string());
        record.fileName = item.value("fileName", std::string());
        record.itag = item.value("itag", 0);
        record.bytes = item.value("bytes", static_cast<int64_t>(0));
        record.fnv1a64 = item.value("fnv1a64", std::string());
        record.createdMs = item.value("createdMs", static_cast<int64_t>(0));
        record.usedMs = item.value("usedMs", static_cast<int64_t>(0));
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
    const CacheRecord* record = find(AudioCache::makeKey(videoId, itag));
    if (!record) return std::nullopt;

    const fs::path file = _directory / record->fileName;
    std::error_code ec;
    if (!fs::exists(file, ec)) return std::nullopt;

    const int64_t size = static_cast<int64_t>(fs::file_size(file, ec));
    if (ec || size != record->bytes) return std::nullopt;

    // Integrity: the sampled FNV-1a must still match, so a truncated half-download is never played.
    if (!record->fnv1a64.empty() && hexHash(AudioCache::sampledFnv1a64(file)) != record->fnv1a64) return std::nullopt;

    for (auto& mutableRecord : _records) {
        if (mutableRecord.key == record->key) mutableRecord.usedMs = ot::core::nowUnixMs();
    }
    save();
    return file;
}

bool AudioCacheStore::put(std::string_view videoId, int itag, const fs::path& file, std::string* error) {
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
    save();
    return true;
}

// ---- StreamResolver -------------------------------------------------------------------------------

struct StreamResolver::Impl {
    YoutubeExplode::YoutubeClient client;
    // The stream info behind the last resolve(), kept so the download reuses the exact stream AND the session
    // (cookies / visitor data) that produced its URL. A standalone HTTP request gets 403 from googlevideo.
    std::shared_ptr<const YoutubeExplode::Videos::Streams::IStreamInfo> last;
};

StreamResolver::StreamResolver() : _impl(std::make_unique<Impl>()) {}
StreamResolver::~StreamResolver() = default;

std::optional<std::string> StreamResolver::normalizeVideoId(std::string_view videoIdOrUrl) {
    const auto id = YoutubeExplode::Videos::VideoId::tryParse(std::string(videoIdOrUrl));
    if (!id) return std::nullopt;
    return id->value();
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
    ResolvedAudioStream result;

    try {
        const auto id = normalizeVideoId(videoId);
        if (!id) {
            result.error = "invalid YouTube video ID or URL";
            return result;
        }
        if (cancellation && cancellation->load(std::memory_order_relaxed)) {
            result.error = "cancelled";
            return result;
        }
        CancellationBridge bridge(cancellation);
        const auto manifest = _impl->client.getStreamManifest(YoutubeExplode::Videos::VideoId(*id), bridge.token());
        const auto audioStreams = manifest.getAudioOnlyStreams();
        if (audioStreams.empty()) {
            result.error = "no audio-only stream in the manifest";
            return result;
        }

        // Prefer the known music itags (251 = Opus 160k, 140 = AAC 128k) rather than trusting list order: a naive
        // "middle of the list" pick lands on 48 kbps itag 139, which is audibly wrong for a music player.
        static constexpr int kHighPreference[] = {251, 140, 250, 249, 139};
        static constexpr int kNormalPreference[] = {140, 251, 139, 250, 249};
        const int* preference = highQuality ? kHighPreference : kNormalPreference;
        const std::size_t preferenceCount = highQuality ? std::size(kHighPreference) : std::size(kNormalPreference);

        std::shared_ptr<const YoutubeExplode::Videos::Streams::AudioOnlyStreamInfo> chosen;
        for (std::size_t i = 0; i < preferenceCount && !chosen; ++i) {
            for (const auto& stream : audioStreams) {
                if (stream && stream->itag() == preference[i]) {
                    chosen = stream;
                    break;
                }
            }
        }
        if (!chosen) chosen = audioStreams.front();   // fall back to whatever the manifest offers first
        if (!chosen) {
            result.error = "stream selection failed";
            return result;
        }

        _impl->last = chosen;
        result.ok = true;
        result.url = chosen->url();
        result.mimeType = chosen->mimeType();
        result.audioCodec = chosen->audioCodec();
        result.extension = extensionFor(result.mimeType);
        result.itag = chosen->itag();
        result.sizeBytes = static_cast<int64_t>(chosen->size().bytes());
        if (const auto rate = chosen->audioSampleRate()) result.sampleRate = *rate;
        if (const auto channels = chosen->audioChannels()) result.channels = *channels;
        if (const auto loudness = chosen->loudnessDb()) {
            result.hasLoudness = true;
            result.loudnessDb = *loudness;
        }
        result.drc = chosen->isDrc();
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

    // Reuse: same video + itag, file present and hash-verified.
    if (const auto cached = cache->tryGet(*id, resolved.itag)) {
        if (onProgress) onProgress(1.0);
        ot::core::Log::info("AudioCache", "reused cached stream for " + *id);
        return cached;
    }

    const fs::path target = cache->directory() / AudioCache::fileNameFor(*id, resolved.itag, resolved.extension);
    const fs::path partial = target.wstring() + L".part";

    // YoutubeExplode fetches ~10 MB ranges over the session's HTTP client: the URL is bound to that session, and a
    // plain GET from a separate client is refused with HTTP 403.
    try {
        CancellationBridge bridge(cancellation);
        _impl->client.videos().streams().download(*_impl->last, partial.string(), onProgress, bridge.token());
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

} // namespace ot::audio
