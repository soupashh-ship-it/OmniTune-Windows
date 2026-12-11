#pragma once

#include "audio/DownloadTranscoder.h"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ot::audio {

class AudioCacheStore;
}

namespace ot::core {
class Settings;
}

namespace ot::audio::downloads {

struct DownloadJobRequest {
    std::filesystem::path sourcePath;       // used when no verified cache entry is available
    std::string videoId;
    int itag = 0;
    bool highQuality = true;
    std::filesystem::path destinationPath; // optional explicit full path
    std::filesystem::path outputDirectory; // optional root when destinationPath is empty
    std::string artistLine;
    std::string album;
    std::string title;
    int64_t trackDurationMs = 0;
    std::vector<CutRange> sponsorCuts;
    Mp3Metadata metadata;
    bool writeLrcSidecar = true;
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(double)> onProgress;
};

struct DownloadJobResult {
    bool ok = false;
    bool skippedExisting = false;
    bool usedVerifiedCache = false;
    bool transcodedToMp3 = false;
    int bitrateKbps = 0;
    std::filesystem::path outputPath;
    TranscodeResult transcode;
    std::string error;
};

// Runs the native offline-download path from the v0.2.1 settings document. It reuses a verified
// {videoId,itag} cache entry, honors downloadMp3Kbps and sponsorBlockEnabled, then atomically publishes output.
DownloadJobResult runDownloadJob(const DownloadJobRequest& request, const ot::core::Settings& settings,
                                 AudioCacheStore* cache = nullptr);

} // namespace ot::audio::downloads
