#include "video/OfficialVideo.h"

#include "audio/Mp4Audio.h"
#include "audio/WebmOpus.h"
#include "core/Http.h"
#include "core/JsonSafe.h"
#include "core/Util.h"
#include "video/VideoStreams.h"

#include <YoutubeExplode/Common/Cancellation.hpp>
#include <YoutubeExplode/YoutubeClient.hpp>
#include <nlohmann/json.hpp>

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <thread>

#pragma comment(lib, "bcrypt.lib")

namespace ot::video {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::string lowerAscii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool containsCi(std::string_view haystack, std::string_view needle) {
    return lowerAscii(haystack).find(lowerAscii(needle)) != std::string::npos;
}

std::vector<float> downsampleTo12kMono(const std::vector<float>& pcm, uint32_t rate, uint32_t channels,
                                        std::size_t maxOutSamples) {
    if (pcm.empty() || rate == 0 || channels == 0) return {};
    const std::size_t inFrames = pcm.size() / channels;
    if (inFrames == 0) return {};
    const double step = static_cast<double>(rate) / 12000.0;
    const std::size_t expected = static_cast<std::size_t>(static_cast<double>(inFrames) / step);
    const std::size_t outCount = (std::min)(maxOutSamples, expected);
    std::vector<float> out(outCount, 0.0f);
    for (std::size_t i = 0; i < outCount; ++i) {
        const std::size_t frameIdx = static_cast<std::size_t>(static_cast<double>(i) * step);
        if (frameIdx >= inFrames) break;
        double sum = 0.0;
        for (uint32_t ch = 0; ch < channels; ++ch) sum += pcm[frameIdx * channels + ch];
        out[i] = static_cast<float>(sum / static_cast<double>(channels));
    }
    return out;
}

bool isValidYouTubeVideoId(std::string_view id) {
    if (id.size() != 11) return false;
    for (unsigned char c : id) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return true;
}

fs::path createUniqueTempSoundtrackPath(std::string_view ext) {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec);
    if (ec || dir.empty()) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint8_t rnd[16]{};
        if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, rnd, sizeof(rnd), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
        std::string name = "omnitune-soundtrack-";
        name.reserve(name.size() + 32 + ext.size());
        for (uint8_t b : rnd) {
            name.push_back(kHex[b >> 4]);
            name.push_back(kHex[b & 0xF]);
        }
        name.append(ext);
        const fs::path candidate = dir / name;
        HANDLE h = ::CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            ::CloseHandle(h);
            return candidate;
        }
        if (::GetLastError() != ERROR_FILE_EXISTS && ::GetLastError() != ERROR_ALREADY_EXISTS) return {};
    }
    return {};
}

bool hasOfficialHint(const std::string& title, const std::string& channel) {
    return containsCi(title, "official video") || containsCi(title, "official music video") ||
           containsCi(title, "music video") || containsCi(channel, "vevo");
}

} // namespace

TimeMap OfficialDecision::timeMap() const {
    TimeMap map;
    if (!anchors.empty()) {
        map.setAnchors(anchors);
    }
    return map;
}

OfficialVideoCache::OfficialVideoCache(fs::path file) : file_(std::move(file)) { load(); }

void OfficialVideoCache::load() {
    entries_.clear();
    dirty_ = false;
    if (file_.empty()) return;
    const auto raw = ot::core::readFileUtf8(file_);
    if (!raw) return;
    const json doc = json::parse(*raw, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return;
    const auto it = doc.find("entries");
    if (it == doc.end() || !it->is_object()) return;

    for (const auto& [key, val] : it->items()) {
        if (!val.is_object()) continue;
        OfficialDecision d;
        d.audioVideoId = ot::core::jsonStr(val, "audioVideoId");
        d.videoId = ot::core::jsonStr(val, "videoId");
        d.title = ot::core::jsonStr(val, "title");
        d.channel = ot::core::jsonStr(val, "channel");
        d.durationSec = ot::core::jsonInt(val, "durationSec", 0);
        d.offsetMs = ot::core::jsonInt64(val, "offsetMs", 0);
        d.confidence = ot::core::jsonFloat(val, "confidence", 0.0f);
        d.verdict = ot::core::jsonStr(val, "verdict");
        d.manual = ot::core::jsonBool(val, "manual", false);
        d.version = ot::core::jsonInt(val, "version", OfficialDecision::kVersion);
        d.decidedAt = ot::core::jsonInt64(val, "decidedAt", 0);
        if (const auto rej = val.find("rejected"); rej != val.end() && rej->is_array()) {
            for (const auto& r : *rej) {
                if (d.rejected.size() >= 64) break;
                if (r.is_string()) d.rejected.push_back(r.get<std::string>());
            }
        }
        if (const auto anc = val.find("anchors"); anc != val.end() && anc->is_array()) {
            for (const auto& a : *anc) {
                if (d.anchors.size() >= 256) break;
                if (a.is_object()) {
                    d.anchors.push_back({ot::core::jsonInt64(a, "s", 0), ot::core::jsonInt64(a, "t", 0)});
                }
            }
        }
        entries_.emplace(key, std::move(d));
        while (entries_.size() > kMaxEntries) {
            auto oldest = entries_.begin();
            for (auto iter = entries_.begin(); iter != entries_.end(); ++iter) {
                if (iter->second.decidedAt < oldest->second.decidedAt) oldest = iter;
            }
            if (oldest == entries_.end()) break;
            entries_.erase(oldest);
        }
    }
}

bool OfficialVideoCache::flush() {
    if (!dirty_ || file_.empty()) return true;
    std::error_code ec;
    if (file_.has_parent_path()) fs::create_directories(file_.parent_path(), ec);
    json root;
    root["version"] = OfficialDecision::kVersion;
    json map = json::object();
    for (const auto& [k, d] : entries_) {
        json entry;
        entry["audioVideoId"] = d.audioVideoId;
        entry["videoId"] = d.videoId;
        entry["title"] = d.title;
        entry["channel"] = d.channel;
        entry["durationSec"] = d.durationSec;
        entry["offsetMs"] = d.offsetMs;
        entry["confidence"] = d.confidence;
        entry["verdict"] = d.verdict;
        entry["manual"] = d.manual;
        entry["version"] = d.version;
        entry["decidedAt"] = d.decidedAt;
        entry["rejected"] = d.rejected;
        json anc = json::array();
        for (const auto& a : d.anchors) anc.push_back({{"s", a.sourceMs}, {"t", a.targetMs}});
        entry["anchors"] = anc;
        map[k] = std::move(entry);
    }
    root["entries"] = std::move(map);
    const bool ok = ot::core::writeFileUtf8(file_, root.dump(2), true);
    if (ok) dirty_ = false;
    return ok;
}

std::optional<OfficialDecision> OfficialVideoCache::find(std::string_view trackKey, std::string_view audioVideoId,
                                                         int64_t nowUnix) const {
    const OfficialDecision* d = raw(trackKey);
    if (!d) return std::nullopt;
    if (d->version != OfficialDecision::kVersion) return std::nullopt;
    if (!audioVideoId.empty() && d->audioVideoId != audioVideoId) return std::nullopt;
    if (!d->hasVideo() && !d->manual) {
        const int64_t ttl = d->verdict == "no-candidates" ? kNoCandidatesTtlSec : kNoneTtlSec;
        if (nowUnix - d->decidedAt > ttl) return std::nullopt;
    }
    return *d;
}

const OfficialDecision* OfficialVideoCache::raw(std::string_view trackKey) const {
    const auto it = entries_.find(std::string(trackKey));
    return it == entries_.end() ? nullptr : &it->second;
}

void OfficialVideoCache::put(std::string_view trackKey, OfficialDecision decision) {
    const std::string key(trackKey);
    while (entries_.size() >= kMaxEntries && !entries_.contains(key)) {
        auto oldest = entries_.begin();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.decidedAt < oldest->second.decidedAt) oldest = it;
        }
        if (oldest == entries_.end()) break;
        entries_.erase(oldest);
    }
    entries_[key] = std::move(decision);
    dirty_ = true;
}

void OfficialVideoCache::rejectVideo(std::string_view trackKey, std::string_view audioVideoId,
                                     std::string_view rejectedId) {
    OfficialDecision updated;
    if (const OfficialDecision* existing = raw(trackKey)) updated = *existing;
    updated.audioVideoId = std::string(audioVideoId);
    if (!rejectedId.empty() && updated.rejected.size() < 64 &&
        std::find(updated.rejected.begin(), updated.rejected.end(), rejectedId) == updated.rejected.end()) {
        updated.rejected.emplace_back(rejectedId);
    }
    if (updated.videoId == rejectedId) {
        updated.videoId.clear();
        updated.anchors.clear();
        updated.verdict = "rejected";
        updated.manual = true;
    }
    updated.decidedAt =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    put(trackKey, std::move(updated));
}

void OfficialVideoCache::erase(std::string_view trackKey) {
    if (entries_.erase(std::string(trackKey)) > 0) dirty_ = true;
}

std::vector<float> decodeSoundtrackMono12k(const fs::path& audioFile, std::size_t maxSamples) {
    std::error_code ec;
    if (audioFile.empty() || !fs::exists(audioFile, ec) || ec) return {};
    const std::string ext = lowerAscii(audioFile.extension().string());
    if (ext == ".webm") {
        std::vector<float> pcm;
        const auto res = ot::audio::decodeOpusWebm(audioFile, 8000, &pcm);
        if (!res.ok || pcm.empty()) return {};
        return downsampleTo12kMono(pcm, res.sampleRate, res.channels, maxSamples);
    }
    std::vector<float> pcm;
    const auto res = ot::audio::decodeMp4File(audioFile, 48000 * 180, &pcm);
    if (!res.ok || pcm.empty()) return {};
    return downsampleTo12kMono(pcm, res.sampleRate, res.channels, maxSamples);
}

AudioAlignment alignSoundtrackFiles(const fs::path& songAudioFile, const fs::path& candidateAudioFile,
                                    uint32_t maxLagMs, float minimumConfidence) {
    const auto song = decodeSoundtrackMono12k(songAudioFile);
    const auto cand = decodeSoundtrackMono12k(candidateAudioFile);
    if (song.empty() || cand.empty()) return {};
    return estimateAudioOffset(song, cand, 12000, maxLagMs, minimumConfidence);
}

std::vector<OfficialCandidate> findOfficialCandidates(std::string_view title, std::string_view artist,
                                                      std::string_view excludeVideoId,
                                                      const std::atomic<bool>* cancellation) {
    std::vector<OfficialCandidate> out;
    if (title.empty() && artist.empty()) return out;
    if (cancellation && cancellation->load(std::memory_order_relaxed)) return out;

    YoutubeExplode::CancellationTokenSource cts;
    std::atomic<bool> stop{false};
    std::thread watcher;
    if (cancellation) {
        watcher = std::thread([&] {
            while (!stop.load(std::memory_order_relaxed)) {
                if (cancellation->load(std::memory_order_relaxed)) {
                    cts.cancel();
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });
    }
    try {
        std::string query(artist);
        if (!query.empty() && !title.empty()) query += ' ';
        query.append(title);
        query += " official music video";

        YoutubeExplode::YoutubeClient client;
        const auto videos = client.search().getVideos(query, 10, cts.token());
        for (const auto& v : videos) {
            const std::string id = v.id().value();
            if (!excludeVideoId.empty() && id == excludeVideoId) continue;
            OfficialCandidate c;
            c.videoId = id;
            c.title = v.title();
            c.channel = v.author().channelTitle();
            if (v.duration()) c.durationSec = static_cast<int>(v.duration()->count() / 1000);
            c.officialHint = hasOfficialHint(c.title, c.channel);
            out.push_back(std::move(c));
        }
        std::stable_sort(out.begin(), out.end(), [](const OfficialCandidate& a, const OfficialCandidate& b) {
            return a.officialHint > b.officialHint;
        });
    } catch (...) {
    }
    stop.store(true, std::memory_order_relaxed);
    if (watcher.joinable()) watcher.join();
    return out;
}

OfficialDecision resolveAndAlignCandidate(const OfficialCandidate& candidate, std::string_view audioVideoId,
                                          const fs::path& songAudioFile,
                                          const std::atomic<bool>* cancellation, bool manual) {
    OfficialDecision d;
    d.audioVideoId = std::string(audioVideoId);
    d.videoId = candidate.videoId;
    d.title = candidate.title;
    d.channel = candidate.channel;
    d.durationSec = candidate.durationSec;
    d.manual = manual;
    d.decidedAt =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();

    if (!isValidYouTubeVideoId(candidate.videoId)) {
        d.verdict = "invalid-video-id";
        if (!manual) d.videoId.clear();
        return d;
    }

    const auto manifest = resolveYouTubeVideoManifest(candidate.videoId, cancellation);
    if (!manifest.ok || manifest.soundtrackUrl.empty()) {
        d.verdict = manifest.error.empty() ? "soundtrack-unavailable" : manifest.error;
        if (!manual) d.videoId.clear();
        return d;
    }

    std::error_code ec;
    const std::string ext = manifest.soundtrackMimeType.find("webm") != std::string::npos ? ".webm" : ".m4a";
    const fs::path tmp = createUniqueTempSoundtrackPath(ext);
    if (tmp.empty()) {
        d.verdict = "soundtrack-temp-failed";
        if (!manual) d.videoId.clear();
        return d;
    }
    struct TempFileGuard {
        fs::path path;
        ~TempFileGuard() {
            if (!path.empty()) {
                std::error_code rmEc;
                fs::remove(path, rmEc);
            }
        }
    } tmpGuard{tmp};
    std::string dlErr;
    const bool downloaded = ot::core::HttpClient::get().download(
        manifest.soundtrackUrl, tmp,
        [&](int64_t, int64_t) { return !cancellation || !cancellation->load(std::memory_order_relaxed); }, &dlErr);
    if (downloaded && !songAudioFile.empty()) {
        const auto align = alignSoundtrackFiles(songAudioFile, tmp);
        if (align.valid) {
            d.offsetMs = align.candidateOffsetMs;
            d.confidence = align.confidence;
            d.anchors = {{0, align.candidateOffsetMs}, {600'000, 600'000 + align.candidateOffsetMs}};
            d.verdict = "aligned";
        } else {
            d.verdict = manual ? "manual-unaligned" : "no-match";
            if (!manual) d.videoId.clear();
        }
    } else if (manual) {
        d.verdict = "manual";
    } else {
        d.verdict = dlErr.empty() ? "soundtrack-download-failed" : dlErr;
        d.videoId.clear();
    }
    return d;
}

} // namespace ot::video
