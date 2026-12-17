// Media Foundation MP3 output, physical SponsorBlock cuts, ID3 tags, shifted lyrics and cache reuse.
#include "audio/AudioCache.h"
#include "audio/DownloadJob.h"
#include "audio/DownloadQueue.h"
#include "audio/DownloadTranscoder.h"
#include "audio/Mp4Audio.h"
#include "audio/ReplayGain.h"
#include "audio/StreamResolver.h"
#include "core/Settings.h"
#include "core/Util.h"
#include "TestHarness.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void writeLe16(std::ofstream& out, uint16_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

void writeLe32(std::ofstream& out, uint32_t value) {
    const char bytes[] = {static_cast<char>(value & 0xff), static_cast<char>((value >> 8) & 0xff),
                          static_cast<char>((value >> 16) & 0xff), static_cast<char>((value >> 24) & 0xff)};
    out.write(bytes, sizeof(bytes));
}

bool writeWave(const fs::path& path, uint32_t seconds) {
    constexpr uint32_t rate = 48'000;
    constexpr uint16_t channels = 2;
    constexpr uint16_t bits = 16;
    const uint32_t frames = rate * seconds;
    const uint32_t dataBytes = frames * channels * (bits / 8);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write("RIFF", 4);
    writeLe32(out, 36 + dataBytes);
    out.write("WAVEfmt ", 8);
    writeLe32(out, 16);
    writeLe16(out, 1);
    writeLe16(out, channels);
    writeLe32(out, rate);
    writeLe32(out, rate * channels * (bits / 8));
    writeLe16(out, channels * (bits / 8));
    writeLe16(out, bits);
    out.write("data", 4);
    writeLe32(out, dataBytes);
    for (uint32_t frame = 0; frame < frames; ++frame) {
        const double t = static_cast<double>(frame) / rate;
        const double sample = 0.38 * std::sin(2.0 * std::numbers::pi * 440.0 * t) +
                              0.12 * std::sin(2.0 * std::numbers::pi * 997.0 * t);
        const int16_t pcm = static_cast<int16_t>(std::lround(sample * 32767.0));
        writeLe16(out, static_cast<uint16_t>(pcm));
        writeLe16(out, static_cast<uint16_t>(pcm));
    }
    return out.good();
}

uint32_t readSyncSafe(const uint8_t* p) {
    return (uint32_t(p[0] & 0x7f) << 21) | (uint32_t(p[1] & 0x7f) << 14) |
           (uint32_t(p[2] & 0x7f) << 7) | (p[3] & 0x7f);
}

std::map<std::string, std::vector<std::vector<uint8_t>>> readId3Frames(const fs::path& file) {
    std::map<std::string, std::vector<std::vector<uint8_t>>> result;
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT(bytes.size() > 10);
    if (bytes.size() < 10 || std::string(bytes.begin(), bytes.begin() + 3) != "ID3") return result;
    const size_t end = 10 + readSyncSafe(bytes.data() + 6);
    EXPECT(end < bytes.size());  // MPEG audio follows the ID3 tag
    for (size_t pos = 10; pos + 10 <= end;) {
        if (bytes[pos] == 0) break;
        const std::string id(bytes.begin() + static_cast<std::ptrdiff_t>(pos),
                             bytes.begin() + static_cast<std::ptrdiff_t>(pos + 4));
        const size_t size = readSyncSafe(bytes.data() + pos + 4);
        if (pos + 10 + size > end) break;
        result[id].emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(pos + 10),
                                bytes.begin() + static_cast<std::ptrdiff_t>(pos + 10 + size));
        pos += 10 + size;
    }
    return result;
}

std::string asString(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

bool containsFrameText(const std::map<std::string, std::vector<std::vector<uint8_t>>>& frames,
                       const std::string& id, const std::string& text) {
    const auto found = frames.find(id);
    if (found == frames.end()) return false;
    return std::any_of(found->second.begin(), found->second.end(), [&](const auto& frame) {
        return asString(frame).find(text) != std::string::npos;
    });
}

void testCutNormalizationAndTimestampShift() {
    const auto cuts = ot::audio::downloads::normalizeCuts({{1'000, 3'000}, {2'500, 4'000}, {19'000, 25'000}}, 20'000);
    EXPECT_EQ(cuts.size(), static_cast<size_t>(2));
    EXPECT_EQ(cuts[0].startMs, static_cast<int64_t>(1'000));
    EXPECT_EQ(cuts[0].endMs, static_cast<int64_t>(4'000));
    EXPECT_EQ(cuts[1].endMs, static_cast<int64_t>(20'000));
    EXPECT(!ot::audio::downloads::shiftTimestampMs(2'000, cuts));
    const auto after = ot::audio::downloads::shiftTimestampMs(10'000, cuts);
    EXPECT(after.has_value());
    EXPECT_EQ(*after, static_cast<int64_t>(7'000));
    EXPECT(ot::audio::downloads::normalizeCuts({{1'000, 2'000}}, 10'000).empty());
}

void testMp3TranscodeTagsAndCacheReuse() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-transcoder-" + std::to_string(::GetCurrentProcessId()));
    const auto cacheDir = root / "audio-cache";
    const auto source = cacheDir / "transcoder-251.wav";
    const auto destination = root / "download.mp3";
    std::error_code ec;
    fs::create_directories(cacheDir, ec);
    EXPECT(!ec);
    EXPECT(writeWave(source, 20));

    ot::audio::AudioCacheStore cache(cacheDir);
    std::string cacheError;
    EXPECT(cache.put("transcoder-test", 251, source, &cacheError));
    const auto cached = cache.tryGet("transcoder-test", 251);
    EXPECT(cached.has_value());
    const uint64_t cacheHashBefore = ot::audio::AudioCache::sampledFnv1a64(source);

    ot::audio::downloads::TranscodeOptions options;
    options.bitrateKbps = 192;
    options.trackDurationMs = 20'000;
    options.cuts = {{5'000, 7'000}};
    options.metadata.title = "Transcoder integration";
    options.metadata.artists = {"OmniTune Test"};
    options.metadata.album = "Native C++";
    options.metadata.albumArtist = "OmniTune";
    options.metadata.trackNumber = 3;
    options.metadata.discNumber = 1;
    options.metadata.year = 2026;
    options.metadata.bpm = 120;
    options.metadata.initialKey = "8A";
    options.metadata.genres = {"Test", "Electronic"};
    options.metadata.encoder = "OmniTune CTest";
    options.metadata.replayGainTrackGainDb = -3.25f;
    options.metadata.replayGainTrackPeak = 0.72f;
    options.metadata.coverMimeType = "image/jpeg";
    options.metadata.coverArt = {0xff, 0xe1, 0x00, 0xff, 0xfe, 0x12, 0x34};
    options.metadata.plainLyrics = "Original lyric text";
    options.metadata.syncedLyrics = {{4'000, -1, "Before cut", {}},
                                     {6'000, -1, "Removed middle", {}},
                                     {10'000, -1, "After cut", {}}};
    std::vector<double> progress;
    options.onProgress = [&](double value) { progress.push_back(value); };

    const auto result = ot::audio::downloads::transcodeToMp3(*cached, destination, options);
    EXPECT(result.ok);
    if (!result.ok) std::fprintf(stderr, "transcoder error: %s\n", result.error.c_str());
    EXPECT_EQ(result.cutCount, static_cast<size_t>(1));
    EXPECT_EQ(result.cutMs, static_cast<int64_t>(2'000));
    EXPECT(result.outputDurationMs >= 17'900 && result.outputDurationMs <= 18'100);
    EXPECT(result.peakLinear > 0.3 && result.peakLinear < 0.6);
    EXPECT_EQ(result.appliedCuts.size(), static_cast<size_t>(1));
    EXPECT(!progress.empty() && progress.back() == 1.0);
    EXPECT(fs::exists(destination));
    EXPECT(!fs::exists(destination.wstring() + L".part.mp3"));

    const auto frames = readId3Frames(destination);
    EXPECT(frames.contains("TIT2"));
    EXPECT(containsFrameText(frames, "TIT2", "Transcoder integration"));
    EXPECT(containsFrameText(frames, "TKEY", "8A"));
    EXPECT(containsFrameText(frames, "TSSE", "OmniTune CTest"));
    EXPECT(frames.contains("TXXX") && frames.at("TXXX").size() >= 2);
    EXPECT(frames.contains("APIC") && frames.at("APIC").size() == 1);
    EXPECT(containsFrameText(frames, "USLT", "Before cut"));
    EXPECT(containsFrameText(frames, "USLT", "After cut"));
    EXPECT(!containsFrameText(frames, "USLT", "Removed middle"));
    EXPECT(frames.contains("SYLT") && frames.at("SYLT").size() == 1);

    const auto gain = ot::audio::replaygain::readTrackGainDb(destination);
    EXPECT(gain.has_value());
    if (gain) EXPECT(std::fabs(*gain + 3.25f) < 0.01f);

    const auto lrc = fs::path(destination).replace_extension(".lrc");
    EXPECT(fs::exists(lrc));
    std::ifstream lrcIn(lrc, std::ios::binary);
    const std::string lrcText((std::istreambuf_iterator<char>(lrcIn)), std::istreambuf_iterator<char>());
    lrcIn.close();
    EXPECT(lrcText.find("[0:04.00]Before cut") != std::string::npos);
    EXPECT(lrcText.find("[0:08.00]After cut") != std::string::npos);
    EXPECT(lrcText.find("Removed middle") == std::string::npos);

    auto decoded = std::make_unique<ot::audio::Mp4AudioSource>();
    std::string decodeError;
    EXPECT(decoded->open(destination, &decodeError));
    std::vector<float> pcm(4'800 * decoded->channels());
    size_t decodedFrames = 0;
    for (;;) {
        const size_t got = decoded->read(pcm.data(), 4'800);
        if (got == 0) break;
        decodedFrames += got;
    }
    EXPECT(decodedFrames > 17 * 48'000 && decodedFrames < 19 * 48'000);

    const auto cachedAgain = cache.tryGet("transcoder-test", 251);
    EXPECT(cachedAgain.has_value());
    EXPECT(cachedAgain && *cachedAgain == *cached);
    EXPECT_EQ(ot::audio::AudioCache::sampledFnv1a64(source), cacheHashBefore);

    decoded.reset(); // release MF before removing the temporary test files
    fs::remove_all(root, ec);
    EXPECT(!ec);
}

void testDownloadJobSettingsAndVerifiedCache() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-download-job-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    const auto cacheDir = root / "audio-cache";
    const auto cachedSource = cacheDir / "download-job-140.wav";
    const auto fallbackSource = root / "fallback.wav";
    fs::create_directories(cacheDir, ec);
    EXPECT(!ec);
    EXPECT(writeWave(cachedSource, 20));
    EXPECT(writeWave(fallbackSource, 4));

    ot::audio::AudioCacheStore cache(cacheDir);
    std::string cacheError;
    EXPECT(cache.put("download-job-test", 140, cachedSource, &cacheError));
    const uint64_t cachedHash = ot::audio::AudioCache::sampledFnv1a64(cachedSource);

    ot::audio::downloads::DownloadJobRequest request;
    request.sourcePath = fallbackSource;
    request.videoId = "download-job-test";
    request.itag = 140;
    request.destinationPath = root / "settings-selected.wav"; // bitrate setting chooses the real extension
    request.title = "Settings selected title";
    request.trackDurationMs = 20'000;
    request.sponsorCuts = {{5'000, 7'000}};
    request.writeLrcSidecar = false;
    request.metadata.artists = {"OmniTune Test"};

    ot::core::Settings mp3Settings;
    mp3Settings.set("downloadMp3Kbps", 192);
    mp3Settings.set("sponsorBlockEnabled", true);
    const auto mp3 = ot::audio::downloads::runDownloadJob(request, mp3Settings, &cache);
    EXPECT(mp3.ok);
    if (!mp3.ok) std::fprintf(stderr, "download job MP3 error: %s\n", mp3.error.c_str());
    EXPECT(mp3.usedVerifiedCache);
    EXPECT(mp3.transcodedToMp3);
    EXPECT_EQ(mp3.bitrateKbps, 192);
    EXPECT(mp3.outputPath.extension() == L".mp3");
    EXPECT(mp3.transcode.ok);
    EXPECT_EQ(mp3.transcode.cutCount, static_cast<size_t>(1));
    EXPECT_EQ(mp3.transcode.cutMs, static_cast<int64_t>(2'000));
    EXPECT(mp3.transcode.outputDurationMs >= 17'900 && mp3.transcode.outputDurationMs <= 18'100);
    const auto jobFrames = readId3Frames(mp3.outputPath);
    EXPECT(containsFrameText(jobFrames, "TIT2", "Settings selected title"));
    EXPECT_EQ(ot::audio::AudioCache::sampledFnv1a64(cachedSource), cachedHash);

    const auto existing = ot::audio::downloads::runDownloadJob(request, mp3Settings, &cache);
    EXPECT(existing.ok && existing.skippedExisting);

    request.destinationPath = root / "no-sponsor.wav";
    ot::core::Settings mp3NoSponsorSettings;
    mp3NoSponsorSettings.set("downloadMp3Kbps", 128);
    mp3NoSponsorSettings.set("sponsorBlockEnabled", false);
    const auto noSponsor = ot::audio::downloads::runDownloadJob(request, mp3NoSponsorSettings, &cache);
    EXPECT(noSponsor.ok);
    if (!noSponsor.ok) std::fprintf(stderr, "download job no-SponsorBlock error: %s\n", noSponsor.error.c_str());
    EXPECT(noSponsor.usedVerifiedCache);
    EXPECT_EQ(noSponsor.bitrateKbps, 128);
    EXPECT(noSponsor.transcodedToMp3);
    EXPECT(noSponsor.transcode.ok);
    EXPECT_EQ(noSponsor.transcode.cutCount, static_cast<size_t>(0));
    EXPECT(noSponsor.transcode.outputDurationMs >= 19'900 && noSponsor.transcode.outputDurationMs <= 20'100);

    request.destinationPath = root / "original.mp3";
    std::vector<double> copyProgress;
    request.onProgress = [&](double value) { copyProgress.push_back(value); };
    ot::core::Settings originalSettings;
    originalSettings.set("downloadMp3Kbps", 0);
    originalSettings.set("sponsorBlockEnabled", true);
    const auto original = ot::audio::downloads::runDownloadJob(request, originalSettings, &cache);
    EXPECT(original.ok);
    if (!original.ok) std::fprintf(stderr, "download job original-copy error: %s\n", original.error.c_str());
    EXPECT(original.usedVerifiedCache);
    EXPECT(!original.transcodedToMp3);
    EXPECT_EQ(original.bitrateKbps, 0);
    EXPECT(original.outputPath.extension() == L".wav");
    EXPECT_EQ(ot::audio::AudioCache::sampledFnv1a64(original.outputPath), cachedHash);
    EXPECT(!copyProgress.empty() && copyProgress.back() == 1.0);

    request.destinationPath.clear();
    request.artistLine = "Test Artist";
    request.album = "Unit Album";
    request.title = "Configured destination";
    ot::core::Settings pathSettings;
    pathSettings.set("downloadMp3Kbps", 0);
    pathSettings.set("sponsorBlockEnabled", true);
    pathSettings.set("downloadsDir", ot::core::toUtf8((root / "configured-downloads").wstring()));
    const auto configured = ot::audio::downloads::runDownloadJob(request, pathSettings, &cache);
    const auto configuredPath = root / "configured-downloads" / "Test Artist" / "Unit Album" / "Configured destination.wav";
    EXPECT(configured.ok);
    if (!configured.ok) std::fprintf(stderr, "download job configured-directory error: %s\n", configured.error.c_str());
    EXPECT_EQ(configured.outputPath, configuredPath);
    EXPECT_EQ(ot::audio::AudioCache::sampledFnv1a64(configured.outputPath), cachedHash);

    fs::remove_all(root, ec);
    EXPECT(!ec);
}

void testDownloadQueueCallsJobsInBackground() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-download-queue-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    fs::create_directories(root, ec);
    EXPECT(!ec);
    const auto source = root / "queue-source.wav";
    EXPECT(writeWave(source, 2));

    ot::core::Settings settings;
    settings.set("downloadMp3Kbps", 0);
    settings.set("downloadsDir", ot::core::toUtf8((root / "downloads").wstring()));
    std::atomic<double> progress{0.0};
    std::mutex progressMutex;
    std::condition_variable progressCv;
    bool progressEntered = false;
    bool releaseProgress = false;
    ot::audio::downloads::DownloadJobRequest request;
    request.sourcePath = source;
    request.artistLine = "Queue Artist";
    request.album = "Queue Album";
    request.title = "Queued copy";
    request.onProgress = [&](double value) {
        progress.store(value, std::memory_order_relaxed);
        std::unique_lock lock(progressMutex);
        if (!progressEntered) {
            progressEntered = true;
            progressCv.notify_all();
            progressCv.wait(lock, [&] { return releaseProgress; });
        }
    };

    {
        ot::audio::downloads::DownloadQueue queue;
        const uint64_t id = queue.enqueue(request, settings);
        EXPECT(id != 0);
        bool workerPaused = false;
        {
            std::unique_lock lock(progressMutex);
            workerPaused = progressCv.wait_for(lock, std::chrono::seconds(5), [&] { return progressEntered; });
        }
        EXPECT(workerPaused);

        auto cancelledRequest = request;
        cancelledRequest.title = "Cancelled copy";
        const uint64_t cancelledId = queue.enqueue(cancelledRequest, settings);
        EXPECT(cancelledId != 0);
        EXPECT(queue.cancel(cancelledId));
        {
            std::lock_guard lock(progressMutex);
            releaseProgress = true;
        }
        progressCv.notify_all();

        const bool idle = queue.waitUntilIdle(std::chrono::seconds(10));
        EXPECT(idle);
        const auto items = queue.snapshot();
        EXPECT_EQ(items.size(), static_cast<size_t>(2));
        if (items.size() >= 1) {
            EXPECT_EQ(items[0].id, id);
            EXPECT(items[0].status == ot::audio::downloads::DownloadQueueStatus::Completed);
            EXPECT(items[0].title == "Queued copy");
            EXPECT(items[0].result.ok);
            EXPECT(items[0].result.outputPath == root / "downloads" / "Queue Artist" / "Queue Album" / "Queued copy.wav");
        }
        if (items.size() >= 2) {
            EXPECT_EQ(items[1].id, cancelledId);
            EXPECT(items[1].status == ot::audio::downloads::DownloadQueueStatus::Cancelled);
            EXPECT(items[1].result.error == "cancelled");
        }
        EXPECT_EQ(progress.load(std::memory_order_relaxed), 1.0);
    }

    EXPECT(fs::exists(root / "downloads" / "Queue Artist" / "Queue Album" / "Queued copy.wav"));
    EXPECT(!fs::exists(root / "downloads" / "Queue Artist" / "Queue Album" / "Cancelled copy.wav"));
    fs::remove_all(root, ec);
    EXPECT(!ec);
}

void testDownloadQueueRetriesFailedRemoteJob() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-download-retry-" + std::to_string(::GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    fs::create_directories(root, ec);
    EXPECT(!ec);
    const auto source = root / "retry-source.wav";
    EXPECT(writeWave(source, 2));

    std::atomic<int> attempts{0};
    ot::audio::downloads::DownloadQueue::RemoteSourceResolver resolver =
        [&](std::string_view videoId, bool, const std::atomic<bool>*,
            const std::function<void(double)>& onProgress, std::string& error)
            -> std::optional<ot::audio::downloads::ResolvedDownloadSource> {
            if (videoId != "dQw4w9WgXcQ") {
                error = "unexpected video id";
                return std::nullopt;
            }
            if (attempts.fetch_add(1, std::memory_order_relaxed) == 0) {
                error = "temporary resolver failure";
                return std::nullopt;
            }
            onProgress(0.5);
            return ot::audio::downloads::ResolvedDownloadSource{source, 140, "Retry title", "Retry artist", 2'000};
        };

    ot::core::Settings settings;
    settings.set("downloadMp3Kbps", 0);
    settings.set("sponsorBlockEnabled", false);
    settings.set("downloadsDir", ot::core::toUtf8((root / "downloads").wstring()));
    ot::audio::downloads::DownloadJobRequest request;
    request.videoId = "dQw4w9WgXcQ";
    request.title = request.videoId;
    request.metadata.title = request.videoId;

    {
        ot::audio::downloads::DownloadQueue queue(nullptr, std::move(resolver));
        const uint64_t id = queue.enqueue(std::move(request), settings);
        EXPECT(id != 0);
        EXPECT(queue.waitUntilIdle(std::chrono::seconds(10)));
        auto items = queue.snapshot();
        EXPECT_EQ(items.size(), static_cast<size_t>(1));
        if (!items.empty()) {
            EXPECT(items[0].status == ot::audio::downloads::DownloadQueueStatus::Failed);
            EXPECT_EQ(items[0].result.error, std::string("temporary resolver failure"));
        }
        EXPECT(queue.retry(id));
        EXPECT(!queue.retry(id));
        EXPECT(queue.waitUntilIdle(std::chrono::seconds(10)));
        items = queue.snapshot();
        EXPECT_EQ(items.size(), static_cast<size_t>(1));
        if (!items.empty()) {
            EXPECT_EQ(items[0].id, id);
            EXPECT(items[0].status == ot::audio::downloads::DownloadQueueStatus::Completed);
            EXPECT(items[0].result.ok);
            EXPECT_EQ(items[0].title, std::string("Retry title"));
            EXPECT_EQ(items[0].result.outputPath,
                      root / "downloads" / "Retry artist" / "Singles" / "Retry title.wav");
        }
    }
    EXPECT_EQ(attempts.load(std::memory_order_relaxed), 2);
    EXPECT(fs::exists(root / "downloads" / "Retry artist" / "Singles" / "Retry title.wav"));
    fs::remove_all(root, ec);
    EXPECT(!ec);
}

void testDownloadQueueResolvesRemoteSourceInBackground() {
    const auto root = fs::temp_directory_path() /
                      ("OmniTune-download-remote-queue-" + std::to_string(::GetCurrentProcessId()));
    const auto cacheDir = root / "audio-cache";
    std::error_code ec;
    fs::remove_all(root, ec);
    ec.clear();
    fs::create_directories(cacheDir, ec);
    EXPECT(!ec);
    const auto cachedSource = cacheDir / "remote-140.wav";
    EXPECT(writeWave(cachedSource, 2));

    constexpr std::string_view videoId = "dQw4w9WgXcQ";
    ot::audio::AudioCacheStore cache(cacheDir);
    std::string cacheError;
    EXPECT(cache.put(videoId, 140, cachedSource, &cacheError));

    std::atomic<bool> resolverCalled{false};
    std::atomic<bool> qualityForwarded{true};
    std::atomic<bool> cancellationForwarded{false};
    std::atomic<bool> remoteProgressMapped{false};
    std::atomic<double> progress{0.0};
    ot::audio::downloads::DownloadQueue::RemoteSourceResolver resolver =
        [&](std::string_view id, bool highQuality, const std::atomic<bool>* cancellation,
            const std::function<void(double)>& onProgress, std::string&) {
            resolverCalled.store(id == videoId, std::memory_order_relaxed);
            qualityForwarded.store(highQuality, std::memory_order_relaxed);
            cancellationForwarded.store(cancellation != nullptr, std::memory_order_relaxed);
            onProgress(0.4);
            return std::optional<ot::audio::downloads::ResolvedDownloadSource>{
                ot::audio::downloads::ResolvedDownloadSource{cachedSource, 140, "Resolved title", "Resolved artist",
                                                            2'000}};
        };
    ot::audio::downloads::DownloadJobRequest request;
    request.videoId = std::string(videoId);
    request.highQuality = false;
    request.title = request.videoId;
    request.metadata.title = request.videoId;
    request.onProgress = [&](double value) {
        if (std::fabs(value - 0.2) < 1e-9) remoteProgressMapped.store(true, std::memory_order_relaxed);
        progress.store(value, std::memory_order_relaxed);
    };

    ot::core::Settings settings;
    settings.set("downloadMp3Kbps", 0);
    settings.set("sponsorBlockEnabled", false);
    settings.set("downloadsDir", ot::core::toUtf8((root / "downloads").wstring()));
    {
        ot::audio::downloads::DownloadQueue queue(&cache, std::move(resolver));
        const uint64_t id = queue.enqueue(std::move(request), settings);
        EXPECT(id != 0);
        EXPECT(queue.waitUntilIdle(std::chrono::seconds(10)));
        const auto items = queue.snapshot();
        EXPECT_EQ(items.size(), static_cast<size_t>(1));
        if (!items.empty()) {
            EXPECT(items[0].status == ot::audio::downloads::DownloadQueueStatus::Completed);
            EXPECT_EQ(items[0].title, std::string("Resolved title"));
            EXPECT_EQ(items[0].artist, std::string("Resolved artist"));
            EXPECT_EQ(items[0].durationMs, static_cast<int64_t>(2'000));
            EXPECT(items[0].result.ok);
            EXPECT(items[0].result.usedVerifiedCache);
            EXPECT_EQ(items[0].result.outputPath,
                      root / "downloads" / "Resolved artist" / "Singles" / "Resolved title.wav");
        }
    }
    EXPECT(resolverCalled.load(std::memory_order_relaxed));
    EXPECT(!qualityForwarded.load(std::memory_order_relaxed));
    EXPECT(cancellationForwarded.load(std::memory_order_relaxed));
    EXPECT(remoteProgressMapped.load(std::memory_order_relaxed));
    EXPECT_EQ(progress.load(std::memory_order_relaxed), 1.0);
    EXPECT(fs::exists(root / "downloads" / "Resolved artist" / "Singles" / "Resolved title.wav"));

    std::mutex cancelMutex;
    std::condition_variable cancelCv;
    bool resolverWaiting = false;
    ot::audio::downloads::DownloadQueue::RemoteSourceResolver cancellableResolver =
        [&](std::string_view, bool, const std::atomic<bool>* cancellation,
            const std::function<void(double)>&, std::string& error)
            -> std::optional<ot::audio::downloads::ResolvedDownloadSource> {
            std::unique_lock lock(cancelMutex);
            resolverWaiting = true;
            cancelCv.notify_all();
            while (!cancellation->load(std::memory_order_relaxed)) cancelCv.wait_for(lock, std::chrono::milliseconds(10));
            error = "cancelled";
            return std::nullopt;
        };
    {
        ot::audio::downloads::DownloadQueue queue(nullptr, std::move(cancellableResolver));
        ot::audio::downloads::DownloadJobRequest cancellableRequest;
        cancellableRequest.videoId = std::string(videoId);
        cancellableRequest.title = "Cancel while resolving";
        const uint64_t id = queue.enqueue(std::move(cancellableRequest), settings);
        EXPECT(id != 0);
        {
            std::unique_lock lock(cancelMutex);
            EXPECT(cancelCv.wait_for(lock, std::chrono::seconds(5), [&] { return resolverWaiting; }));
        }
        EXPECT(queue.cancel(id));
        EXPECT(queue.waitUntilIdle(std::chrono::seconds(5)));
        const auto items = queue.snapshot();
        EXPECT_EQ(items.size(), static_cast<size_t>(1));
        if (!items.empty()) {
            EXPECT(items[0].status == ot::audio::downloads::DownloadQueueStatus::Cancelled);
            EXPECT(items[0].result.error == "cancelled");
        }
    }

    fs::remove_all(root, ec);
    EXPECT(!ec);
}

} // namespace

int main() {
    testCutNormalizationAndTimestampShift();
    testMp3TranscodeTagsAndCacheReuse();
    testDownloadJobSettingsAndVerifiedCache();
    testDownloadQueueCallsJobsInBackground();
    testDownloadQueueRetriesFailedRemoteJob();
    testDownloadQueueResolvesRemoteSourceInBackground();
    return ottest::report("transcoder_test");
}
