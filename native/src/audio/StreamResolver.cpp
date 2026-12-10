#include "audio/StreamResolver.h"

#include "core/AppPaths.h"
#include "core/Http.h"
#include "core/Log.h"
#include "core/Util.h"

#include <YoutubeExplode/YoutubeClient.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>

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

ResolvedAudioStream StreamResolver::resolve(std::string_view videoId, bool highQuality) {
    ResolvedAudioStream result;

    try {
        const auto manifest = _impl->client.getStreamManifest(YoutubeExplode::Videos::VideoId(std::string(videoId)));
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
        result.error = ex.what();
        return result;
    }
}

std::optional<fs::path> StreamResolver::fetchToCache(std::string_view videoId, bool highQuality, std::string* error) {
    const auto& paths = ot::core::AppPaths::get();
    AudioCacheStore store(paths.audioCache);

    const ResolvedAudioStream resolved = resolve(videoId, highQuality);
    if (!resolved.ok) {
        if (error) *error = resolved.error;
        return std::nullopt;
    }

    // Reuse: same video + itag, file present and hash-verified.
    if (const auto cached = store.tryGet(videoId, resolved.itag)) {
        ot::core::Log::info("AudioCache", "reused cached stream for " + std::string(videoId));
        return cached;
    }

    const fs::path target = paths.audioCache / AudioCache::fileNameFor(videoId, resolved.itag, resolved.extension);
    const fs::path partial = target.wstring() + L".part";

    // YoutubeExplode fetches ~10 MB ranges over the session's HTTP client: the URL is bound to that session, and a
    // plain GET from a separate client is refused with HTTP 403.
    try {
        _impl->client.videos().streams().download(*_impl->last, partial.string());
    } catch (const std::exception& ex) {
        std::error_code ec;
        fs::remove(partial, ec);
        if (error) *error = ex.what();
        return std::nullopt;
    }

    std::error_code ec;
    fs::rename(partial, target, ec);
    if (ec) {
        fs::remove(partial, ec);
        if (error) *error = "could not move the download into place";
        return std::nullopt;
    }

    if (!store.put(videoId, resolved.itag, target, error)) return std::nullopt;
    ot::core::Log::info("AudioCache", "cached " + target.filename().string());
    return target;
}

} // namespace ot::audio
