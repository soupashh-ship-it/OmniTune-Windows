#include "audio/DownloadJob.h"

#include "audio/StreamResolver.h"
#include "core/AppPaths.h"
#include "core/Settings.h"
#include "core/SponsorBlock.h"
#include "core/Util.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <string_view>

namespace ot::audio::downloads {
namespace {

std::wstring safePathSegment(std::string_view value, std::wstring_view fallback) {
    std::wstring result = ot::core::toWide(value);
    for (wchar_t& ch : result) {
        if (ch < 32 || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' || ch == L'/' ||
            ch == L'\\' || ch == L'|' || ch == L'?' || ch == L'*')
            ch = L'_';
    }
    while (!result.empty() && (result.back() == L' ' || result.back() == L'.')) result.pop_back();
    if (result.empty()) result = fallback;
    std::wstring stem = result.substr(0, result.find(L'.'));
    std::transform(stem.begin(), stem.end(), stem.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towupper(c)); });
    static constexpr std::array<std::wstring_view, 22> reserved{
        L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7",
        L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"};
    if (std::find(reserved.begin(), reserved.end(), stem) != reserved.end()) result.insert(result.begin(), L'_');
    if (result.size() > 180) result.resize(180);
    return result;
}

std::filesystem::path chooseDestination(const DownloadJobRequest& request, const ot::core::Settings& settings,
                                        const std::filesystem::path& source, int bitrateKbps) {
    std::wstring extension = bitrateKbps > 0 ? L".mp3" : source.extension().wstring();
    if (extension.empty()) extension = L".audio";
    if (!request.destinationPath.empty()) {
        auto destination = request.destinationPath;
        destination.replace_extension(extension);
        return destination;
    }
    std::filesystem::path root = request.outputDirectory;
    if (root.empty()) {
        const std::string configured = settings.text("downloadsDir");
        root = configured.empty() ? ot::core::AppPaths::defaultDownloadsDir() : ot::core::fs::path(ot::core::toWide(configured));
    }
    const std::wstring artist = safePathSegment(request.artistLine, L"Unknown Artist");
    const std::wstring album = safePathSegment(request.album, L"Singles");
    const std::string titleText = !request.title.empty() ? request.title
                                  : (!request.metadata.title.empty() ? request.metadata.title : ot::core::toUtf8(source.stem().wstring()));
    const std::wstring title = safePathSegment(titleText, L"Untitled");
    return root / artist / album / (title + extension);
}

void removeStaging(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

bool copyOriginal(const std::filesystem::path& source, const std::filesystem::path& destination,
                  const DownloadJobRequest& request, std::string& error) {
    const auto staging = std::filesystem::path(destination.wstring() + L".part");
    removeStaging(staging);
    std::ifstream in(source, std::ios::binary);
    std::ofstream out(staging, std::ios::binary | std::ios::trunc);
    if (!in || !out) {
        error = "could not open the original-download staging files";
        removeStaging(staging);
        return false;
    }
    const int64_t total = [&] {
        std::error_code ec;
        const uint64_t bytes = std::filesystem::file_size(source, ec);
        return ec || bytes > static_cast<uint64_t>(INT64_MAX) ? int64_t{0} : static_cast<int64_t>(bytes);
    }();
    int64_t done = 0;
    std::array<char, 64 * 1024> buffer{};
    while (in && !(request.cancel && request.cancel->load(std::memory_order_relaxed))) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = in.gcount();
        if (count > 0) {
            out.write(buffer.data(), count);
            done += count;
            if (request.onProgress && total > 0)
                request.onProgress(std::clamp(static_cast<double>(done) / total, 0.0, 0.99));
        }
    }
    out.flush();
    out.close();
    if (request.cancel && request.cancel->load(std::memory_order_relaxed)) {
        error = "cancelled";
        removeStaging(staging);
        return false;
    }
    if (!in.eof() || !out.good()) {
        error = "failed while copying the original audio source";
        removeStaging(staging);
        return false;
    }
    if (!::MoveFileExW(staging.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "could not publish the original audio file";
        removeStaging(staging);
        return false;
    }
    if (request.onProgress) request.onProgress(1.0);
    return true;
}

bool writeLrcSidecarAtomic(const std::filesystem::path& audioDestination,
                           const Mp3Metadata& metadata,
                           const std::vector<LyricLine>& lyrics,
                           std::string& error) {
    if (lyrics.empty()) return true;
    std::filesystem::path lrcDest = audioDestination;
    lrcDest.replace_extension(L".lrc");
    const std::filesystem::path staging(lrcDest.wstring() + L".part");
    removeStaging(staging);
    std::string content;
    if (!metadata.title.empty()) content += "[ti:" + metadata.title + "]\n";
    if (!metadata.artists.empty()) {
        std::string joined;
        for (const auto& a : metadata.artists) {
            if (a.empty()) continue;
            if (!joined.empty()) joined += ", ";
            joined += a;
        }
        if (!joined.empty()) content += "[ar:" + joined + "]\n";
    }
    if (!metadata.album.empty()) content += "[al:" + metadata.album + "]\n";
    for (const auto& line : lyrics) {
        const int64_t ms = (std::max)(int64_t{0}, line.timeMs);
        const int64_t minutes = ms / 60'000;
        const int64_t seconds = (ms / 1'000) % 60;
        const int64_t centis = (ms % 1'000) / 10;
        char ts[32]{};
        std::snprintf(ts, sizeof(ts), "[%02lld:%02lld.%02lld]",
                      static_cast<long long>(minutes),
                      static_cast<long long>(seconds),
                      static_cast<long long>(centis));
        content += ts;
        content += line.text;
        content.push_back('\n');
    }
    std::ofstream out(staging, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "could not open LRC sidecar staging file";
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    out.close();
    if (!out.good() || !::MoveFileExW(staging.c_str(), lrcDest.c_str(),
                                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        removeStaging(staging);
        error = "could not publish LRC sidecar file";
        return false;
    }
    return true;
}

} // namespace

DownloadJobResult runDownloadJob(const DownloadJobRequest& request, const ot::core::Settings& settings,
                                 AudioCacheStore* cache) {
    DownloadJobResult result;
    result.bitrateKbps = std::max(0, settings.integer("downloadMp3Kbps"));

    try {
        if (request.cancel && request.cancel->load(std::memory_order_relaxed)) {
            result.error = "cancelled";
            return result;
        }
        std::filesystem::path source = request.sourcePath;
        if (cache && !request.videoId.empty() && request.itag > 0) {
            if (auto cached = cache->tryGet(request.videoId, request.itag)) {
                source = *cached;
                result.usedVerifiedCache = true;
            }
        }
        if (source.empty() || !std::filesystem::exists(source)) {
            result.error = "no readable source file or verified cache entry was available";
            return result;
        }
        result.outputPath = chooseDestination(request, settings, source, result.bitrateKbps);
        std::error_code ec;
        if (!result.outputPath.parent_path().empty())
            std::filesystem::create_directories(result.outputPath.parent_path(), ec);
        if (ec) {
            result.error = "could not create the download destination directory";
            return result;
        }
        if (std::filesystem::exists(result.outputPath)) {
            result.ok = true;
            result.skippedExisting = true;
            return result;
        }

        if (result.bitrateKbps > 0) {
            TranscodeOptions options;
            options.bitrateKbps = result.bitrateKbps;
            options.trackDurationMs = request.trackDurationMs;
            if (settings.flag("sponsorBlockEnabled")) options.cuts = request.sponsorCuts;
            options.metadata = request.metadata;
            if (options.metadata.title.empty()) options.metadata.title = request.title;
            const bool embedLyrics = settings.flag("lyricsInDownloads");
            if (!embedLyrics) options.metadata.syncedLyrics.clear();
            options.writeLrcSidecar = request.writeLrcSidecar && embedLyrics;
            options.cancel = request.cancel;
            options.onProgress = request.onProgress;
            result.transcode = transcodeToMp3(source, result.outputPath, options);
            if (!result.transcode.ok) {
                result.error = result.transcode.error;
                return result;
            }
            result.transcodedToMp3 = true;
        } else {
            if (!copyOriginal(source, result.outputPath, request, result.error)) return result;
            const bool embedLyrics = settings.flag("lyricsInDownloads");
            if (request.writeLrcSidecar && embedLyrics && !request.metadata.syncedLyrics.empty()) {
                Mp3Metadata meta = request.metadata;
                if (meta.title.empty()) meta.title = request.title;
                if (meta.artists.empty() && !request.artistLine.empty()) meta.artists.push_back(request.artistLine);
                if (meta.album.empty() && !request.album.empty()) meta.album = request.album;
                std::string lrcErr;
                writeLrcSidecarAtomic(result.outputPath, meta, request.metadata.syncedLyrics, lrcErr);
            }
            // D6-17: Preserve offline SponsorBlock segments as .sb.json sidecar when original stream is kept.
            if (settings.flag("sponsorBlockEnabled") && !request.sponsorCuts.empty()) {
                std::vector<ot::core::SponsorBlock::Segment> sbSegs;
                sbSegs.reserve(request.sponsorCuts.size());
                for (const auto& cut : request.sponsorCuts) {
                    if (cut.endMs > cut.startMs) {
                        ot::core::SponsorBlock::Segment seg{};
                        seg.startMs = cut.startMs;
                        seg.endMs = cut.endMs;
                        seg.category = "sponsor";
                        seg.videoDurationMs = request.trackDurationMs;
                        sbSegs.push_back(std::move(seg));
                    }
                }
                if (!sbSegs.empty()) {
                    ot::core::SponsorBlock::saveSegmentsSidecar(result.outputPath.wstring(), sbSegs);
                }
            }
        }
        result.ok = true;
        return result;
    } catch (const std::exception& ex) {
        result.error = ex.what();
        return result;
    } catch (...) {
        result.error = "unexpected offline download job failure";
        return result;
    }
}

} // namespace ot::audio::downloads
