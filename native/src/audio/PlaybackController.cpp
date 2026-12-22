#include "audio/PlaybackController.h"

#include "audio/AltSource.h"
#include "audio/HttpMediaBuffer.h"
#include "audio/MixGains.h"
#include "audio/TrackPreview.h"
#include "core/Log.h"
#include "core/Util.h"

#include <objbase.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <exception>
#include <utility>

namespace ot::audio {

namespace {

bool isValidUtf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 && c >= 0xC2) {
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80) {
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size() &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 2]) & 0xC0) == 0x80 &&
                   (static_cast<unsigned char>(s[i + 3]) & 0xC0) == 0x80 && c <= 0xF4) {
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

std::string trimAscii(std::string_view s) {
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= 0x20) s.remove_prefix(1);
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= 0x20) s.remove_suffix(1);
    return std::string(s);
}

void truncateUtf8(std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return;
    size_t n = maxBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
}

float computeLoudnessGainDb(int targetLufs, double trackLoudnessDb) {
    // Allow up to +8.0 dB boost (Loud -11 / Very loud -7 LUFS) matching ShadeTube 0.18.0; peaks are limiter-guarded.
    return static_cast<float>(std::clamp(static_cast<double>(targetLufs) + 14.0 - trackLoudnessDb, -20.0, 8.0));
}

} // namespace

std::string PlaybackController::sanitizeIcyText(std::string_view raw) {
    // Bound raw input before decoding to prevent pathological header payloads.
    if (raw.size() > 1024) raw = raw.substr(0, 1024);
    std::string utf8;
    if (isValidUtf8(raw)) {
        utf8.assign(raw);
    } else {
        // Fallback: interpret raw bytes as ISO-8859-1 / Latin-1 -> UTF-8.
        utf8.reserve(raw.size() * 2);
        for (char ch : raw) {
            const auto b = static_cast<unsigned char>(ch);
            if (b < 0x80) {
                utf8.push_back(static_cast<char>(b));
            } else {
                utf8.push_back(static_cast<char>(0xC0 | (b >> 6)));
                utf8.push_back(static_cast<char>(0x80 | (b & 0x3F)));
            }
        }
    }
    std::string cleaned;
    cleaned.reserve(utf8.size());
    bool lastSpace = false;
    for (char ch : utf8) {
        const auto b = static_cast<unsigned char>(ch);
        if (b == '\0') break;
        if (b < 0x20 || b == 0x7F) {
            if (!lastSpace && !cleaned.empty()) {
                cleaned.push_back(' ');
                lastSpace = true;
            }
            continue;
        }
        if (b == ' ') {
            if (!lastSpace && !cleaned.empty()) {
                cleaned.push_back(' ');
                lastSpace = true;
            }
            continue;
        }
        cleaned.push_back(ch);
        lastSpace = false;
    }
    cleaned = trimAscii(cleaned);
    truncateUtf8(cleaned, 256);
    return cleaned;
}

std::pair<std::string, std::string> PlaybackController::parseIcyTitle(std::string_view raw) {
    const std::string clean = sanitizeIcyText(raw);
    if (clean.empty()) return {};
    // Common Shoutcast/Icecast separator "Artist - Title" (also en-dash / em-dash).
    for (std::string_view sep : {" - ", " \xE2\x80\x93 ", " \xE2\x80\x94 "}) {
        const size_t pos = clean.find(sep);
        if (pos != std::string::npos && pos > 0 && pos + sep.size() < clean.size()) {
            std::string artist = trimAscii(std::string_view(clean).substr(0, pos));
            std::string title = trimAscii(std::string_view(clean).substr(pos + sep.size()));
            if (!artist.empty() && !title.empty()) return {artist, title};
        }
    }
    return {{}, clean};
}

std::wstring PlaybackController::formatAudioBadge(std::string_view codec, int bitrateKbps) {
    std::string c(codec);
    std::transform(c.begin(), c.end(), c.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::wstring label;
    if (c.find("opus") != std::string::npos) label = L"OPUS";
    else if (c.find("flac") != std::string::npos) label = L"FLAC";
    else if (c.find("mp4a") != std::string::npos || c.find("aac") != std::string::npos || c == "m4a") label = L"AAC";
    else if (c.find("mp3") != std::string::npos || c.find("mpeg") != std::string::npos) label = L"MP3";
    else if (c.find("vorbis") != std::string::npos || c == "ogg") label = L"OGG";
    else if (c.find("alac") != std::string::npos) label = L"ALAC";
    else if (c.find("wav") != std::string::npos || c.find("pcm") != std::string::npos) label = L"WAV";
    else if (!c.empty()) {
        std::string up = c;
        std::transform(up.begin(), up.end(), up.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        if (up.size() > 8) up.resize(8);
        label = ot::core::toWide(up);
    }
    if (label.empty()) return {};
    if (bitrateKbps > 0) return label + L" \u00B7 " + std::to_wstring(bitrateKbps);
    return label;
}

std::string PlaybackController::detectLocalCodec(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (ext == ".flac") return "flac";
    if (ext == ".mp3") return "mp3";
    if (ext == ".m4a" || ext == ".aac" || ext == ".mp4") return "aac";
    if (ext == ".opus" || ext == ".webm") return "opus";
    if (ext == ".ogg" || ext == ".oga") return "vorbis";
    if (ext == ".wav") return "wav";
    if (ext == ".alac") return "alac";
    return {};
}

int PlaybackController::estimateLocalBitrateKbps(const std::filesystem::path& file, int64_t durationMs) {
    if (durationMs <= 1000) return 0;
    std::error_code ec;
    const auto sz = std::filesystem::file_size(file, ec);
    if (ec || sz == 0) return 0;
    const double kbps = (static_cast<double>(sz) * 8.0) / static_cast<double>(durationMs);
    const int rounded = static_cast<int>(std::lround(kbps));
    return (rounded >= 16 && rounded <= 4000) ? rounded : 0;
}

struct PlaybackController::PreviewPortImpl final : preview::Port {
    explicit PreviewPortImpl(PlaybackController& owner) : owner_(owner) {}

    std::string currentTrackId() const override { return owner_._trackId; }
    bool canPreview(const preview::PreviewTrack& t) const override {
        return t.playable && (!t.localPath.empty() || !t.id.empty() || !t.videoId.empty() || !t.title.empty() ||
                              !t.artist.empty());
    }
    bool lookup(uint64_t, const preview::Collection&) override { return false; }

    bool start(uint64_t id, const preview::PreviewTrack& song) override {
        pendingError.clear();
        if (!song.localPath.empty()) {
            if (!owner_._engine.startPreview(song.localPath, pendingStartMs, pendingGain, &pendingError)) {
                return false;
            }
            owner_._previewTrackId = song.id;
            owner_._previewError.clear();
            owner_._previewStartedMs = ot::core::nowUnixMs();
            startedLocal = true;
            return true;
        }
        // Online resolve path: caller spawns worker after releasing _settingsMutex.
        const uint64_t gen = owner_._previewGen.fetch_add(1, std::memory_order_acq_rel) + 1;
        auto job = std::make_shared<PreviewResolveJob>();
        job->gen = gen;
        job->sessionId = id;
        job->trackId = song.id;
        job->startMs = pendingStartMs;
        job->gain = pendingGain;
        owner_._previewJob = job;
        owner_._previewTrackId = song.id;
        owner_._previewError.clear();
        spawnJob = std::move(job);
        startedLocal = false;
        return true;
    }

    void stop(uint64_t) override {
        owner_._previewGen.fetch_add(1, std::memory_order_acq_rel);
        if (owner_._previewJob) {
            owner_._previewJob->cancel.store(true, std::memory_order_release);
            owner_._previewJob.reset();
        }
        owner_._engine.stopPreview();
        owner_._previewTrackId.clear();
        owner_._previewStartedMs = 0;
        spawnJob.reset();
        startedLocal = false;
    }

    PlaybackController& owner_;
    int64_t pendingStartMs = 0;
    float pendingGain = 1.0f;
    bool startedLocal = false;
    std::string pendingError;
    std::shared_ptr<PreviewResolveJob> spawnJob;
};

PlaybackController::PlaybackController()
    : _previewPort(std::make_unique<PreviewPortImpl>(*this)),
      _previewSession(std::make_unique<preview::Session>(*_previewPort)) {}

PlaybackController::~PlaybackController() {
    cancelPreviewResolve();
    cancelPreload();
    stop();
}

void PlaybackController::syncPreviewActiveLocked() {
    const auto ph = _previewSession->phase();
    const bool active = ph == preview::Phase::Looking || ph == preview::Phase::Resolving ||
                        ph == preview::Phase::Playing || _engine.previewActive();
    _previewJobActive.store(active, std::memory_order_release);
}

void PlaybackController::setStreamDependencies(std::shared_ptr<StreamResolver> resolver,
                                               std::shared_ptr<AudioCacheStore> cache) {
    std::lock_guard lock(_settingsMutex);
    _resolver = std::move(resolver);
    _cache = std::move(cache);
}

bool PlaybackController::playFile(const std::filesystem::path& file, std::string title, std::string artist,
                                  int64_t durationHintMs, std::wstring_view outputDeviceId, bool exclusive,
                                  float volume, std::string* error) {
    stop();
    const uint64_t gen = _generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    (void)gen;
    {
        std::lock_guard lock(_settingsMutex);
        _error.clear();
    }
    std::string engineError;
    if (!_engine.open(file, &engineError)) {
        std::string msg = engineError.empty() ? "could not open the audio file" : std::move(engineError);
        {
            std::lock_guard lock(_settingsMutex);
            _error = msg;
        }
        if (error) *error = msg;
        return false;
    }
    _engine.setOutputDeviceId(outputDeviceId);

    if (!_output.open(outputDeviceId, static_cast<int>(_engine.sampleRate()), 2, exclusive)) {
        std::string msg = ot::core::toUtf8(_output.lastError());
        {
            std::lock_guard lock(_settingsMutex);
            _error = msg;
        }
        _engine.close();
        if (error) *error = msg;
        return false;
    }

    const std::string codec = detectLocalCodec(file);
    const int64_t durForRate = _engine.durationMs() > 0 ? _engine.durationMs() : durationHintMs;
    const int bitrate = estimateLocalBitrateKbps(file, durForRate);
    {
        std::lock_guard lock(_settingsMutex);
        _file = file;
        _title = std::move(title);
        _artist = std::move(artist);
        _trackId.clear();
        _videoId.clear();
        _coverSource.clear();
        _durationHintMs = durationHintMs;
        _streamIsWebm = false;
        _fromCache = false;
        _audioCodec = codec;
        _audioBitrateKbps = bitrate;
        _audioSource = "local";
        _audioItag = 0;
        _volume = volume;
        _engine.setSpeech(_speech);
        _engine.setEqualizer(_equalizer);
        _engine.setCrossfeed(_crossfeedPreset);
        _engine.setDeviceEqProfiles(_deviceEqProfiles);
        _engine.setVolume(_volume);
        _engine.setReplayGain(0.0f, 1.0f);
        _engine.setPlaybackSpeed(_playbackSpeed);
        _engine.setFadeOutGain(1.0f);
        _hasTrackLoudness = false;
    }
    if (!_output.startRender([this](float* out, std::size_t frames) { return render(out, frames); })) {
        const std::string msg = "could not start the audio output thread";
        _output.close();
        _engine.close();
        {
            std::lock_guard lock(_settingsMutex);
            _error = msg;
            _file.clear();
            _title.clear();
            _artist.clear();
        }
        if (error) *error = msg;
        return false;
    }
    _engine.play();
    if (error) error->clear();
    return true;
}

bool PlaybackController::playCloudTrack(CloudTrackRequest request, std::wstring_view outputDeviceId, bool exclusive,
                                        float volume, std::string* error) {
    stop();
    _generation.fetch_add(1, std::memory_order_acq_rel);

    std::shared_ptr<StreamResolver> resolver;
    std::shared_ptr<AudioCacheStore> cache;
    {
        std::lock_guard lock(_settingsMutex);
        _error.clear();
        if (!_resolver) _resolver = std::make_shared<StreamResolver>();
        resolver = _resolver;
        cache = _cache;
        _volume = volume;
    }

    std::string altKindCfg;
    std::string altInstCfg;
    bool altScCfg = true;
    ResolvedAudioStream preloadedHit;
    {
        std::lock_guard lock(_settingsMutex);
        _trackId = request.trackId;
        _videoId = request.videoId;
        _coverSource = request.coverSource;
        _title = request.title;
        _artist = request.artist;
        _durationHintMs = request.durationHintMs;
        _streamIsWebm = false;
        _fromCache = false;
        _audioCodec.clear();
        _audioBitrateKbps = 0;
        _audioSource.clear();
        _audioItag = 0;
        altKindCfg = !request.altSource.empty() ? request.altSource : _altSourceKind;
        altInstCfg = !request.altSourceInstance.empty() ? request.altSourceInstance : _altSourceInstance;
        altScCfg = request.altSoundCloud && _altSoundCloud;
        if (!request.trackId.empty() && _preloadedTrackId == request.trackId && _preloadedStream.ok &&
            !request.bypassCache) {
            preloadedHit = std::move(_preloadedStream);
            _preloadedTrackId.clear();
            _preloadedStream = {};
        }
    }

    _cloudCancel.store(false, std::memory_order_release);
    _cloudActive.store(false, std::memory_order_release);
    _cloudFailed.store(false, std::memory_order_release);
    _cloudErrorKind.store(EngineErrorKind::None, std::memory_order_release);
    _pendingSeekMs.store(request.startMs > 0 ? request.startMs : -1, std::memory_order_release);
    _pendingAutoplay.store(request.autoplay, std::memory_order_release);
    _cloudStarting.store(true, std::memory_order_release);

    const std::wstring deviceId(outputDeviceId);
    try {
        _cloudStartThread = std::thread([this, req = std::move(request), resolver = std::move(resolver), cache,
                                         deviceId, exclusive, altKindCfg, altInstCfg, altScCfg,
                                         preloadedHit = std::move(preloadedHit)]() mutable {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            auto failWorker = [&](EngineErrorKind kind, std::string message) {
                std::lock_guard lock(_settingsMutex);
                ot::core::Log::warn("Playback", "playCloudTrack failed vid=" + _videoId + ": " + message);
                _error = std::move(message);
                _cloudErrorKind.store(kind, std::memory_order_release);
                _cloudFailed.store(true, std::memory_order_release);
            };
            if (FAILED(com)) {
                failWorker(EngineErrorKind::Other, "COM could not be initialized for stream playback");
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            std::filesystem::path cachedPath;
            std::string knownVideoId;
            if (auto norm = StreamResolver::normalizeVideoId(req.videoId)) knownVideoId = *norm;
            else if (req.trackId.size() == 14 && req.trackId.rfind("yt:", 0) == 0) {
                if (auto normId = StreamResolver::normalizeVideoId(req.trackId.substr(3))) knownVideoId = *normId;
            }
            if (!req.bypassCache && cache && !knownVideoId.empty()) {
                if (auto hit = cache->tryGetAny(knownVideoId, req.allowWebm)) {
                    cachedPath = *hit;
                }
            }
            ot::core::Log::info("Playback",
                                "playCloudTrack start id=" + req.trackId + " vid=" + knownVideoId +
                                    " allowWebm=" + (req.allowWebm ? "1" : "0") +
                                    " cache=" + (cachedPath.empty() ? "miss" : ot::core::toUtf8(cachedPath.filename().wstring())));

            ResolvedAudioStream resolved;
            std::string activeSourceLabel = "youtube";
            if (cachedPath.empty()) {
                if (preloadedHit.ok) {
                    resolved = std::move(preloadedHit);
                    activeSourceLabel = "preload";
                } else {
                    TrackResolveRequest treq;
                    treq.trackId = req.trackId;
                    treq.videoId = !knownVideoId.empty() ? knownVideoId : req.videoId;
                    treq.title = req.title;
                    treq.artist = req.artist;
                    treq.album = req.album;
                    treq.durationMs = req.durationHintMs > 0 ? req.durationHintMs : 0;

                    const bool wantHigh = req.qualityTier != 1 && req.highQuality;
                    resolved = resolver->resolveTrack(treq, wantHigh, req.allowWebm, req.bypassCache, &_cloudCancel);
                    if (_cloudCancel.load(std::memory_order_acquire)) {
                        ::CoUninitialize();
                        _cloudStarting.store(false, std::memory_order_release);
                        return;
                    }
                    // Wave 2A (D2-16): AltSource fallback (Piped / Invidious + SoundCloud) when primary YouTube fails.
                    if (!resolved.ok) {
                        const auto altKind = alt::parseKind(altKindCfg);
                        const std::string fallbackVid = !knownVideoId.empty() ? knownVideoId : req.videoId;
                        if (altKind != alt::Kind::Off && fallbackVid.size() == 11) {
                            const auto served = alt::AltSourceClient::resolveVideo(
                                altKind, altInstCfg, fallbackVid, req.allowWebm, req.qualityTier == 1, &_cloudCancel);
                            if (served.ok) {
                                resolved.ok = true;
                                resolved.videoId = fallbackVid;
                                resolved.url = served.stream.url;
                                resolved.mimeType = served.stream.mimeType;
                                resolved.audioCodec = served.stream.codec;
                                resolved.itag = served.stream.itag;
                                resolved.sizeBytes = served.stream.contentLength;
                                resolved.extension =
                                    served.stream.mimeType.find("webm") != std::string::npos ? ".webm" : ".m4a";
                                resolved.matchedTitle = served.title;
                                resolved.matchedArtist = served.artist;
                                activeSourceLabel = served.sourceLabel;
                            }
                        }
                        if (!resolved.ok && altScCfg && !req.title.empty()) {
                            const auto sc = alt::AltSourceClient::resolveSoundCloud(
                                req.title, req.artist, req.durationHintMs, &_cloudCancel);
                            if (sc.ok) {
                                resolved.ok = true;
                                resolved.url = sc.stream.url;
                                resolved.mimeType = sc.stream.mimeType;
                                resolved.audioCodec = sc.stream.codec;
                                resolved.extension = ".mp3";
                                resolved.matchedTitle = sc.title;
                                resolved.matchedArtist = sc.artist;
                                activeSourceLabel = "soundcloud";
                            }
                        }
                    }
                }
                if (_cloudCancel.load(std::memory_order_acquire)) {
                    ::CoUninitialize();
                    _cloudStarting.store(false, std::memory_order_release);
                    return;
                }
                if (!resolved.ok) {
                    if (cache && !knownVideoId.empty()) {
                        if (auto offlineHit = cache->tryGetAny(knownVideoId, true)) cachedPath = *offlineHit;
                    }
                    if (cachedPath.empty()) {
                        const bool isUnsupported =
                            resolved.error.find("no playable") != std::string::npos ||
                            resolved.error.find("stream") != std::string::npos;
                        failWorker(isUnsupported ? EngineErrorKind::Other : EngineErrorKind::Network,
                                   resolved.error.empty() ? "could not resolve track stream" : resolved.error);
                        ::CoUninitialize();
                        _cloudStarting.store(false, std::memory_order_release);
                        return;
                    }
                } else if (!req.bypassCache && cache && !resolved.videoId.empty() && activeSourceLabel == "youtube") {
                    if (auto hit = cache->tryGet(resolved.videoId, resolved.itag)) {
                        cachedPath = *hit;
                    }
                }
            }

            if (_cloudCancel.load(std::memory_order_acquire)) {
                ::CoUninitialize();
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            _engine.setOutputDeviceId(deviceId);
            {
                std::lock_guard lock(_settingsMutex);
                _engine.setSpeech(_speech);
                _engine.setEqualizer(_equalizer);
                _engine.setCrossfeed(_crossfeedPreset);
                _engine.setDeviceEqProfiles(_deviceEqProfiles);
                _engine.setVolume(_volume);
                _engine.setPlaybackSpeed(_playbackSpeed);
                _engine.setFadeOutGain(1.0f);
                _normalizeVolume = req.normalizeVolume;
                _loudnessTarget = req.loudnessTarget;
                _hasTrackLoudness = resolved.hasLoudness;
                _trackLoudnessDb = resolved.loudnessDb;
                if (req.normalizeVolume && resolved.hasLoudness) {
                    const float gainDb = computeLoudnessGainDb(req.loudnessTarget, resolved.loudnessDb);
                    _engine.setReplayGain(gainDb, 1.0f);
                } else {
                    _engine.setReplayGain(0.0f, 1.0f);
                }
                if (!resolved.videoId.empty()) _videoId = resolved.videoId;
                _streamIsWebm = cachedPath.empty() ? (resolved.extension == ".webm")
                                                   : (cachedPath.extension() == L".webm");
                _fromCache = !cachedPath.empty();
                _audioItag = resolved.itag;
                _audioSource = _fromCache ? "cache" : activeSourceLabel;
                if (!_fromCache) {
                    _audioCodec = !resolved.audioCodec.empty() ? resolved.audioCodec
                                                               : (_streamIsWebm ? "opus" : "aac");
                    if (resolved.itag == 141 || resolved.itag == 774) _audioBitrateKbps = 256;
                    else if (resolved.itag == 251) _audioBitrateKbps = 160;
                    else if (resolved.itag == 250) _audioBitrateKbps = 70;
                    else if (resolved.itag == 249) _audioBitrateKbps = 50;
                    else if (resolved.itag == 140) _audioBitrateKbps = 128;
                    else if (resolved.itag == 139) _audioBitrateKbps = 48;
                    else if (resolved.sizeBytes > 0 && req.durationHintMs > 1000) {
                        _audioBitrateKbps = static_cast<int>(
                            std::lround((static_cast<double>(resolved.sizeBytes) * 8.0) /
                                        static_cast<double>(req.durationHintMs)));
                    } else {
                        _audioBitrateKbps = 0;
                    }
                } else {
                    _audioCodec = detectLocalCodec(cachedPath);
                    _audioBitrateKbps = estimateLocalBitrateKbps(cachedPath, req.durationHintMs);
                }
            }

            bool opened = false;
            EngineErrorKind errKind = EngineErrorKind::None;
            std::string errMsg;
            if (!cachedPath.empty()) {
                opened = _engine.open(cachedPath, &errMsg);
                if (!opened) errKind = EngineErrorKind::UnsupportedFormat;
            } else {
                auto buffer = std::make_shared<HttpMediaBuffer>(resolved.url, std::wstring{}, resolved.sizeBytes);
                if (cache && !resolved.videoId.empty() && resolved.itag > 0) {
                    std::string vid = resolved.videoId;
                    int itag = resolved.itag;
                    std::string ext = resolved.extension;
                    std::weak_ptr<AudioCacheStore> weakCache = cache;
                    buffer->setOnComplete([weakCache, vid = std::move(vid), itag, ext = std::move(ext)](
                                              const uint8_t* data, int64_t length) {
                        if (auto lockedCache = weakCache.lock()) {
                            lockedCache->storeBytes(vid, itag, ext, data, length, nullptr);
                        }
                    });
                }
                {
                    std::lock_guard lock(_settingsMutex);
                    _activeStreamBuffer = buffer;
                }
                buffer->start();
                opened = _engine.openStream(buffer, resolved.mimeType, &errKind, &errMsg, 48000);
                if (!opened) {
                    if (buffer->expired() && !resolved.videoId.empty()) resolver->forgetStream(resolved.videoId);
                    buffer->cancel();
                    std::lock_guard lock(_settingsMutex);
                    _activeStreamBuffer.reset();
                }
            }

            if (_cloudCancel.load(std::memory_order_acquire)) {
                _engine.close();
                ::CoUninitialize();
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            if (!opened) {
                failWorker(errKind == EngineErrorKind::None ? EngineErrorKind::Other : errKind,
                           errMsg.empty() ? "failed to open audio stream" : errMsg);
                ::CoUninitialize();
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            if (!_output.open(deviceId, static_cast<int>(_engine.sampleRate()), 2, exclusive)) {
                const std::string devErr = ot::core::toUtf8(_output.lastError());
                _engine.close();
                failWorker(EngineErrorKind::Device, devErr.empty() ? "audio output device failed" : devErr);
                ::CoUninitialize();
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            if (!_output.startRender([this](float* out, std::size_t frames) { return render(out, frames); })) {
                _output.close();
                _engine.close();
                failWorker(EngineErrorKind::Device, "could not start the audio output thread");
                ::CoUninitialize();
                _cloudStarting.store(false, std::memory_order_release);
                return;
            }

            {
                std::lock_guard lock(_settingsMutex);
                _file = cachedPath;
                if (_title.empty() && !resolved.matchedTitle.empty()) _title = resolved.matchedTitle;
                if (_artist.empty() && !resolved.matchedArtist.empty()) _artist = resolved.matchedArtist;
                _previewTrackId.clear();
                _error.clear();
            }

            const int64_t seekTarget = _pendingSeekMs.exchange(-1, std::memory_order_acq_rel);
            if (seekTarget > 0) _engine.seekMs(seekTarget);
            _cloudActive.store(true, std::memory_order_release);
            const bool autoplay = _pendingAutoplay.load(std::memory_order_acquire);
            if (autoplay) _engine.play();
            std::string logVid;
            bool logFromCache = false;
            {
                std::lock_guard lock(_settingsMutex);
                logVid = _videoId;
                logFromCache = _fromCache;
            }
            ot::core::Log::info("Playback",
                                "playCloudTrack ready vid=" + logVid + " autoplay=" + (autoplay ? "1" : "0") +
                                    " playing=" + (_engine.playing() ? "1" : "0") +
                                    " fromCache=" + (logFromCache ? "1" : "0"));
            ::CoUninitialize();
            _cloudStarting.store(false, std::memory_order_release);
        });
    } catch (const std::exception&) {
        _cloudStarting.store(false, std::memory_order_release);
        _cloudFailed.store(true, std::memory_order_release);
        _cloudErrorKind.store(EngineErrorKind::Other, std::memory_order_release);
        const std::string msg = "could not start stream resolution worker";
        {
            std::lock_guard lock(_settingsMutex);
            _error = msg;
        }
        if (error) *error = msg;
        return false;
    }
    if (error) error->clear();
    return true;
}

bool PlaybackController::playRadio(std::string stationId, std::string stationUrl, std::string title,
                                   std::string artist, std::wstring coverSource,
                                   std::wstring_view outputDeviceId, bool exclusive, float volume,
                                   std::string* error) {
    stop();
    const uint64_t radioGen = _generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    {
        std::lock_guard lock(_settingsMutex);
        _error.clear();
        _radioTrackId = std::move(stationId);
        _radioCoverSource = std::move(coverSource);
        _radioStationName = title;
        _radioStreamTitle.clear();
        _title = std::move(title);
        _artist = std::move(artist);
        _volume = volume;
        _hasTrackLoudness = false;
    }
    _radioCancel.store(false, std::memory_order_relaxed);
    _radioActive.store(false, std::memory_order_relaxed);
    _radioStarting.store(true, std::memory_order_release);
    const std::wstring deviceId(outputDeviceId);
    try {
        _radioStartThread = std::thread([this, radioGen, stationUrl = std::move(stationUrl), deviceId, exclusive] {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(com)) {
                std::lock_guard lock(_settingsMutex);
                _error = "COM could not be initialized for radio playback";
            } else {
                std::string startError;
                _engine.setOutputDeviceId(deviceId);
                {
                    std::lock_guard lock(_settingsMutex);
                    _engine.setSpeech(_speech);
                    _engine.setEqualizer(_equalizer);
                    _engine.setDeviceEqProfiles(_deviceEqProfiles);
                    _engine.setVolume(_volume);
                    _engine.setPlaybackSpeed(1.0f);
                    _engine.setFadeOutGain(1.0f);
                }

                auto onIcyTitle = [this, radioGen](std::string_view rawTitle) {
                    if (_generation.load(std::memory_order_acquire) != radioGen) return;
                    const std::string clean = sanitizeIcyText(rawTitle);
                    if (clean.empty()) return;
                    const auto [parsedArtist, parsedTitle] = parseIcyTitle(clean);
                    std::lock_guard lock(_settingsMutex);
                    if (_generation.load(std::memory_order_acquire) != radioGen) return;
                    _radioStreamTitle = clean;
                    if (!parsedTitle.empty()) {
                        _title = parsedTitle;
                        _artist = parsedArtist.empty() ? _radioStationName : parsedArtist;
                    }
                };
                const bool streamStarted = _radio.start(_engine, stationUrl, onIcyTitle, &startError, &_radioCancel);
                if (!streamStarted) {
                    std::lock_guard lock(_settingsMutex);
                    _error = std::move(startError);
                } else if (_radioCancel.load(std::memory_order_relaxed)) {
                    std::lock_guard lock(_settingsMutex);
                    _error = "radio playback cancelled";
                } else {
                    {
                        std::lock_guard lock(_settingsMutex);
                        _engine.setSpeech(_speech);
                        _engine.setEqualizer(_equalizer);
                        _engine.setDeviceEqProfiles(_deviceEqProfiles);
                        _engine.setVolume(_volume);
                    }
                    if (!_output.open(deviceId, static_cast<int>(_engine.sampleRate()), 2, exclusive)) {
                        std::lock_guard lock(_settingsMutex);
                        _error = ot::core::toUtf8(_output.lastError());
                    } else if (!_output.startRender([this](float* out, std::size_t frames) {
                                   return render(out, frames);
                               })) {
                        std::lock_guard lock(_settingsMutex);
                        _error = "could not start the radio audio output thread";
                    } else {
                        {
                            std::lock_guard lock(_settingsMutex);
                            _audioCodec.clear();
                            _audioBitrateKbps = 0;
                            _audioSource.clear();
                            _audioItag = 0;
                            _previewTrackId.clear();
                            _error.clear();
                        }
                        _radioActive.store(true, std::memory_order_release);
                    }
                }
                if (!_radioActive.load(std::memory_order_acquire)) {
                    _output.close();
                    _radio.stop();
                    _engine.close();
                }
                ::CoUninitialize();
            }
            _radioStarting.store(false, std::memory_order_release);
        });
    } catch (const std::exception&) {
        _radioStarting.store(false, std::memory_order_release);
        const std::string msg = "could not start the radio connection worker";
        {
            std::lock_guard lock(_settingsMutex);
            _radioTrackId.clear();
            _radioCoverSource.clear();
            _title.clear();
            _artist.clear();
            _error = msg;
        }
        if (error) *error = msg;
        return false;
    }
    if (error) error->clear();
    return true;
}

void PlaybackController::toggle() {
    if (_radioStarting.load(std::memory_order_acquire)) return;
    if (_cloudStarting.load(std::memory_order_acquire)) {
        const bool next = !_pendingAutoplay.load(std::memory_order_acquire);
        _pendingAutoplay.store(next, std::memory_order_release);
        return;
    }
    bool hasFile = false;
    std::string logVid;
    int64_t durationHint = -1;
    {
        std::lock_guard lock(_settingsMutex);
        hasFile = !_file.empty();
        logVid = _videoId;
        durationHint = _durationHintMs;
    }
    if (!hasFile && !_radioActive.load(std::memory_order_acquire) &&
        !_cloudActive.load(std::memory_order_acquire))
        return;
    if (_engine.playing()) {
        ot::core::Log::info("Playback", "toggle -> pause vid=" + logVid);
        _engine.pause();
        return;
    }
    const int64_t duration = _radioActive.load(std::memory_order_acquire)
                                 ? -1
                                 : _engine.durationMs() > 0 ? _engine.durationMs() : durationHint;
    if (duration > 0 && _engine.positionMs() >= duration) _engine.seekMs(0);
    ot::core::Log::info("Playback", "toggle -> play vid=" + logVid);
    _engine.play();
}

void PlaybackController::pause() {
    if (_cloudStarting.load(std::memory_order_acquire)) {
        std::string logVid;
        {
            std::lock_guard lock(_settingsMutex);
            logVid = _videoId;
        }
        ot::core::Log::info("Playback", "pause while starting -> autoplay=0 vid=" + logVid);
        _pendingAutoplay.store(false, std::memory_order_release);
        return;
    }
    if (!_radioStarting.load(std::memory_order_acquire)) {
        if (_engine.playing()) {
            std::string logVid;
            {
                std::lock_guard lock(_settingsMutex);
                logVid = _videoId;
            }
            ot::core::Log::info("Playback", "pause vid=" + logVid);
        }
        _engine.pause();
    }
}

void PlaybackController::seekMs(int64_t positionMs) {
    if (positionMs < 0) positionMs = 0;
    bool hasFile = false;
    int64_t durationHint = -1;
    {
        std::lock_guard lock(_settingsMutex);
        hasFile = !_file.empty();
        durationHint = _durationHintMs;
    }
    if (_cloudStarting.load(std::memory_order_acquire)) {
        if (durationHint > 0) positionMs = (std::min)(positionMs, durationHint);
        _pendingSeekMs.store(positionMs, std::memory_order_release);
        return;
    }
    if ((!hasFile && !_cloudActive.load(std::memory_order_acquire)) ||
        _radioStarting.load(std::memory_order_acquire))
        return;
    const int64_t duration = _engine.durationMs() > 0 ? _engine.durationMs() : durationHint;
    if (duration > 0) positionMs = (std::min)(positionMs, duration);
    _engine.seekMs(positionMs);
}

void PlaybackController::stop() {
    if (_radioStarting.load(std::memory_order_acquire)) _radioCancel.store(true, std::memory_order_relaxed);
    if (_cloudStarting.load(std::memory_order_acquire)) _cloudCancel.store(true, std::memory_order_release);
    _radio.stop();
    {
        std::shared_ptr<HttpMediaBuffer> buf;
        {
            std::lock_guard lock(_settingsMutex);
            buf = std::move(_activeStreamBuffer);
        }
        if (buf) buf->cancel();
    }
    if (_radioStartThread.joinable()) _radioStartThread.join();
    if (_cloudStartThread.joinable()) _cloudStartThread.join();
    _radioStarting.store(false, std::memory_order_release);
    _cloudStarting.store(false, std::memory_order_release);
    _engine.pause();
    if (_output.isOpen()) _output.stopRender();
    if (_output.isOpen()) _output.drainWithFade(10);
    _output.close();
    _radio.stop();
    _engine.close();
    {
        std::lock_guard lock(_settingsMutex);
        _file.clear();
        _title.clear();
        _artist.clear();
        _trackId.clear();
        _videoId.clear();
        _coverSource.clear();
        _radioTrackId.clear();
        _radioCoverSource.clear();
        _radioStationName.clear();
        _radioStreamTitle.clear();
        _audioCodec.clear();
        _audioBitrateKbps = 0;
        _audioSource.clear();
        _audioItag = 0;
        _previewTrackId.clear();
        _error.clear();
        _durationHintMs = -1;
        _streamIsWebm = false;
        _fromCache = false;
        _hasTrackLoudness = false;
    }
    _engine.setFadeOutGain(1.0f);
    _radioActive.store(false, std::memory_order_release);
    _cloudActive.store(false, std::memory_order_release);
    _cloudFailed.store(false, std::memory_order_release);
    _cloudErrorKind.store(EngineErrorKind::None, std::memory_order_release);
    _pendingSeekMs.store(-1, std::memory_order_release);
    _sourceBuffer.clear();
}

void PlaybackController::setVolume(float volume) {
    std::lock_guard lock(_settingsMutex);
    _volume = volume;
    if (!_radioStarting.load(std::memory_order_acquire)) _engine.setVolume(volume);
}

void PlaybackController::setSpeech(SpeechDsp speech) {
    std::lock_guard lock(_settingsMutex);
    _speech = speech;
    if (!_radioStarting.load(std::memory_order_acquire)) _engine.setSpeech(speech);
}

void PlaybackController::setEqualizer(const EqSettings& settings) {
    std::lock_guard lock(_settingsMutex);
    _equalizer = settings;
    if (!_radioStarting.load(std::memory_order_acquire)) _engine.setEqualizer(settings);
}

void PlaybackController::setCrossfeed(CrossfeedPreset preset) {
    std::lock_guard lock(_settingsMutex);
    _crossfeedPreset = preset;
    _engine.setCrossfeed(preset);
}

void PlaybackController::setAltSource(std::string kind, std::string instance, bool soundCloud) {
    std::lock_guard lock(_settingsMutex);
    _altSourceKind = kind.empty() ? "off" : std::move(kind);
    _altSourceInstance = std::move(instance);
    _altSoundCloud = soundCloud;
}

void PlaybackController::preloadTrack(CloudTrackRequest request) {
    if (request.trackId.empty() && request.videoId.empty()) return;
    std::shared_ptr<StreamResolver> resolver;
    {
        std::lock_guard lock(_settingsMutex);
        if (_preloadedTrackId == request.trackId && _preloadedStream.ok) return;
        if (_preloadBusy.load(std::memory_order_acquire) && _preloadingTrackId == request.trackId) return;
        if (!_resolver) _resolver = std::make_shared<StreamResolver>();
        resolver = _resolver;
    }
    cancelPreload();
    _preloadCancel.store(false, std::memory_order_release);
    _preloadBusy.store(true, std::memory_order_release);
    {
        std::lock_guard lock(_settingsMutex);
        _preloadingTrackId = request.trackId;
    }
    try {
        _preloadThread = std::thread([this, req = std::move(request), resolver = std::move(resolver)]() {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(com)) {
                TrackResolveRequest treq;
                treq.trackId = req.trackId;
                treq.videoId = req.videoId;
                treq.title = req.title;
                treq.artist = req.artist;
                treq.album = req.album;
                treq.durationMs = req.durationHintMs > 0 ? req.durationHintMs : 0;
                const bool wantHigh = req.qualityTier != 1 && req.highQuality;
                auto res = resolver->resolveTrack(treq, wantHigh, req.allowWebm, false, &_preloadCancel);
                if (!_preloadCancel.load(std::memory_order_acquire) && res.ok) {
                    std::lock_guard lock(_settingsMutex);
                    _preloadedTrackId = req.trackId;
                    _preloadedStream = std::move(res);
                }
                ::CoUninitialize();
            }
            {
                std::lock_guard lock(_settingsMutex);
                _preloadingTrackId.clear();
            }
            _preloadBusy.store(false, std::memory_order_release);
        });
    } catch (const std::exception&) {
        std::lock_guard lock(_settingsMutex);
        _preloadingTrackId.clear();
        _preloadBusy.store(false, std::memory_order_release);
    }
}

void PlaybackController::cancelPreload() {
    _preloadCancel.store(true, std::memory_order_release);
    if (_preloadThread.joinable()) _preloadThread.join();
    _preloadBusy.store(false, std::memory_order_release);
    std::lock_guard lock(_settingsMutex);
    _preloadingTrackId.clear();
}

bool PlaybackController::isTrackPreloaded(std::string_view trackId) const {
    std::lock_guard lock(_settingsMutex);
    return !trackId.empty() && _preloadedTrackId == trackId && _preloadedStream.ok;
}

bool PlaybackController::startPreviewFile(const std::filesystem::path& file, std::string trackId, int64_t startMs,
                                          float gain, std::string* error) {
    preview::PreviewTrack pt;
    pt.id = std::move(trackId);
    pt.localPath = file.wstring();
    pt.playable = true;
    const double nowMs = static_cast<double>(ot::core::nowUnixMs());

    std::lock_guard lock(_settingsMutex);
    _previewPort->pendingStartMs = (std::max<int64_t>)(0, startMs);
    _previewPort->pendingGain = gain;
    _previewPort->startedLocal = false;
    _previewPort->pendingError.clear();
    _previewPort->spawnJob.reset();
    _previewSession->mode = preview::Mode::Menu;
    const bool ok = _previewSession->begin(preview::songTarget(pt), preview::Trigger::Menu, nowMs) &&
                    _previewPort->startedLocal;
    if (ok) {
        _previewSession->audioStarted(_previewSession->id(), nowMs);
        syncPreviewActiveLocked();
        return true;
    }
    if (error) {
        if (!_previewPort->pendingError.empty()) *error = _previewPort->pendingError;
        else if (_previewSession->hint() == preview::Hint::AlreadyPlaying) *error = "Track is already playing.";
        else *error = "Could not start preview playback.";
    }
    syncPreviewActiveLocked();
    return false;
}

void PlaybackController::cancelPreviewResolve() {
    _previewGen.fetch_add(1, std::memory_order_acq_rel);
    std::lock_guard lock(_settingsMutex);
    if (_previewJob) {
        _previewJob->cancel.store(true, std::memory_order_release);
        _previewJob.reset();
    }
    if (_previewSession && (_previewSession->phase() == preview::Phase::Looking ||
                            _previewSession->phase() == preview::Phase::Resolving)) {
        _previewSession->escape();
    }
    syncPreviewActiveLocked();
}

bool PlaybackController::startPreviewOnline(CloudTrackRequest request, int64_t startMs, float gain,
                                            std::string* error) {
    std::shared_ptr<StreamResolver> resolver;
    std::shared_ptr<AudioCacheStore> cache;
    {
        std::lock_guard lock(_settingsMutex);
        resolver = _resolver;
        cache = _cache;
    }
    if (!resolver) {
        if (error) *error = "Stream resolver unavailable for online preview.";
        return false;
    }
    if (request.videoId.empty() && request.title.empty() && request.artist.empty()) {
        if (error) *error = "Track has no stream identifier for preview.";
        return false;
    }

    // Fast path: already cached on disk for known videoId.
    if (cache && !request.videoId.empty()) {
        for (int itag : {251, 140, 250, 249}) {
            if (const auto hit = cache->tryGet(request.videoId, itag)) {
                return startPreviewFile(*hit, request.trackId, startMs, gain, error);
            }
        }
    }

    std::shared_ptr<PreviewResolveJob> job;
    {
        std::lock_guard lock(_settingsMutex);
        preview::PreviewTrack pt;
        pt.id = request.trackId;
        pt.videoId = request.videoId;
        pt.title = request.title;
        pt.artist = request.artist;
        pt.album = request.album;
        pt.durationMs = request.durationHintMs;
        pt.playable = true;
        _previewPort->pendingStartMs = (std::max<int64_t>)(0, startMs);
        _previewPort->pendingGain = gain;
        _previewPort->startedLocal = false;
        _previewPort->pendingError.clear();
        _previewPort->spawnJob.reset();
        _previewSession->mode = preview::Mode::Menu;
        const double nowMs = static_cast<double>(ot::core::nowUnixMs());
        const bool began = _previewSession->begin(preview::songTarget(pt), preview::Trigger::Menu, nowMs);
        job = std::move(_previewPort->spawnJob);
        if (!began || !job) {
            if (error) {
                if (_previewSession->hint() == preview::Hint::AlreadyPlaying) *error = "Track is already playing.";
                else *error = "Could not start online preview.";
            }
            syncPreviewActiveLocked();
            return false;
        }
        syncPreviewActiveLocked();
    }

    try {
        std::thread([job, resolver, request = std::move(request)]() mutable {
            const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            try {
                if (FAILED(com)) {
                    job->error = "COM initialization failed for preview.";
                } else {
                    std::string vid = request.videoId;
                    if (vid.empty() && !job->cancel.load(std::memory_order_acquire)) {
                        TrackResolveRequest tr;
                        tr.trackId = request.trackId;
                        tr.title = request.title;
                        tr.artist = request.artist;
                        tr.album = request.album;
                        tr.durationMs = request.durationHintMs > 0 ? request.durationHintMs : 0;
                        const auto resolved = resolver->resolveTrack(tr, false, true, false, &job->cancel);
                        vid = resolved.videoId;
                    }
                    if (!job->cancel.load(std::memory_order_acquire)) {
                        if (vid.empty()) {
                            job->error = "Could not match track for preview.";
                        } else {
                            std::string err;
                            const auto file = resolver->fetchToCache(vid, false, &err, nullptr, nullptr, &job->cancel);
                            if (!job->cancel.load(std::memory_order_acquire)) {
                                if (file && !file->empty()) {
                                    job->file = *file;
                                    job->ok = true;
                                } else {
                                    job->error = err.empty() ? "Could not buffer preview audio." : std::move(err);
                                }
                            }
                        }
                    }
                }
            } catch (const std::exception& ex) {
                job->error = ex.what();
            } catch (...) {
                job->error = "Preview fetch failed.";
            }
            if (SUCCEEDED(com)) ::CoUninitialize();
            job->done.store(true, std::memory_order_release);
        }).detach();
    } catch (const std::exception& ex) {
        cancelPreviewResolve();
        if (error) *error = ex.what();
        return false;
    }
    return true;
}

void PlaybackController::stopPreview() {
    std::lock_guard lock(_settingsMutex);
    _previewSession->escape();
    _previewPort->stop(_previewSession->id());
    _previewError.clear();
    syncPreviewActiveLocked();
}

void PlaybackController::setDeviceEqProfiles(std::map<std::wstring, PeqProfile> profiles) {
    std::lock_guard lock(_settingsMutex);
    _deviceEqProfiles = std::move(profiles);
    if (!_radioStarting.load(std::memory_order_acquire)) _engine.setDeviceEqProfiles(_deviceEqProfiles);
}

void PlaybackController::setPlaybackSpeed(float speed) {
    const float clamped = std::clamp(speed, 0.5f, 2.0f);
    std::lock_guard lock(_settingsMutex);
    _playbackSpeed = clamped;
    if (!_radioActive.load(std::memory_order_acquire) && !_radioStarting.load(std::memory_order_acquire)) {
        _engine.setPlaybackSpeed(clamped);
    }
}

float PlaybackController::playbackSpeed() const {
    std::lock_guard lock(_settingsMutex);
    return _playbackSpeed;
}

void PlaybackController::setLoudnessSettings(bool normalizeVolume, int targetLufs) {
    std::lock_guard lock(_settingsMutex);
    _normalizeVolume = normalizeVolume;
    _loudnessTarget = targetLufs;
    if (_radioActive.load(std::memory_order_acquire) || _radioStarting.load(std::memory_order_acquire)) return;
    if (_normalizeVolume && _hasTrackLoudness) {
        _engine.setReplayGain(computeLoudnessGainDb(_loudnessTarget, _trackLoudnessDb), 1.0f);
    } else {
        _engine.setReplayGain(0.0f, 1.0f);
    }
}

void PlaybackController::setFadeOutGain(float gain01) {
    _engine.setFadeOutGain(gain01);
}

bool PlaybackController::beginTransition(const std::filesystem::path& incomingFile, std::string_view mode,
                                         int crossfadeSec, std::string* error) {
    if (crossfadeSec <= 0 || mode == "off" || _radioActive.load(std::memory_order_acquire)) {
        if (error) *error = "transition disabled";
        return false;
    }
    const int clampedSec = std::clamp(crossfadeSec, 1, 12);
    if (mode == "automix") {
        if (_engine.beginAutoMixCrossfade(incomingFile, clampedSec, error)) return true;
        // Fallback to equal-power crossfade when AutoMix analysis or speech DSP prevents beat-matching.
        return _engine.beginCrossfade(incomingFile, static_cast<int64_t>(clampedSec) * 1000, error);
    }
    return _engine.beginCrossfade(incomingFile, static_cast<int64_t>(clampedSec) * 1000, error);
}

PlaybackSnapshot PlaybackController::snapshot() {
    // Poll completed async online preview resolve jobs and advance PreviewSession (single source of truth).
    const double nowMs = static_cast<double>(ot::core::nowUnixMs());
    std::shared_ptr<PreviewResolveJob> finishedPreview;
    {
        std::lock_guard lock(_settingsMutex);
        if (_previewJob && _previewJob->done.load(std::memory_order_acquire)) {
            finishedPreview = std::move(_previewJob);
        }
    }
    if (finishedPreview &&
        !finishedPreview->cancel.load(std::memory_order_acquire) &&
        finishedPreview->gen == _previewGen.load(std::memory_order_acquire)) {
        if (finishedPreview->ok && !finishedPreview->file.empty()) {
            std::string previewErr;
            if (_engine.startPreview(finishedPreview->file, finishedPreview->startMs, finishedPreview->gain,
                                     &previewErr)) {
                std::lock_guard lock(_settingsMutex);
                _previewTrackId = finishedPreview->trackId;
                _previewError.clear();
                _previewStartedMs = ot::core::nowUnixMs();
                _previewSession->audioStarted(finishedPreview->sessionId, nowMs);
                syncPreviewActiveLocked();
            } else {
                ot::core::Log::warn("Preview", "engine startPreview failed: " + previewErr);
                std::lock_guard lock(_settingsMutex);
                _previewError = previewErr.empty() ? "Could not start preview playback." : std::move(previewErr);
                _previewSession->failed(finishedPreview->sessionId, nowMs);
                syncPreviewActiveLocked();
            }
        } else {
            ot::core::Log::warn("Preview", "online preview failed: " + finishedPreview->error);
            std::lock_guard lock(_settingsMutex);
            _previewError = finishedPreview->error.empty() ? "Could not load track preview." : finishedPreview->error;
            _previewSession->failed(finishedPreview->sessionId, nowMs);
            syncPreviewActiveLocked();
        }
    }
    {
        std::lock_guard lock(_settingsMutex);
        const auto prevPhase = _previewSession->phase();
        _previewSession->tick(nowMs);
        if (prevPhase == preview::Phase::Resolving &&
            _previewSession->phase() == preview::Phase::Hint &&
            _previewSession->hint() == preview::Hint::Failed && _previewError.empty()) {
            _previewError = "Preview request timed out.";
        }
        syncPreviewActiveLocked();
    }

    const uint64_t gen = _generation.load(std::memory_order_acquire);
    if (_radioStarting.load(std::memory_order_acquire)) {
        std::lock_guard lock(_settingsMutex);
        std::string previewErr = std::move(_previewError);
        _previewError.clear();
        return {{}, _title, _artist, {}, 0, -1, false, true, true, true, _radioTrackId, _radioCoverSource, {}, gen,
                false, false, EngineErrorKind::None, false, false, _radioStationName, _radioStreamTitle, false, false,
                1.0f, {}, 0, "radio", 0, _engine.previewActive() || (_previewJob != nullptr), _previewTrackId,
                std::move(previewErr), _preloadBusy.load(std::memory_order_relaxed), _preloadedTrackId};
    }

    if (_cloudStarting.load(std::memory_order_acquire)) {
        std::lock_guard lock(_settingsMutex);
        const int64_t pendingSeek = _pendingSeekMs.load(std::memory_order_acquire);
        std::string previewErr = std::move(_previewError);
        _previewError.clear();
        return {{}, _title, _artist, {}, pendingSeek > 0 ? pendingSeek : 0, _durationHintMs, false, true, true, false,
                _trackId, _coverSource, _videoId, gen, false, false, EngineErrorKind::None, false, false, {}, {},
                false, false, _playbackSpeed, _audioCodec, _audioBitrateKbps, _audioSource, _audioItag,
                _engine.previewActive() || (_previewJob != nullptr), _previewTrackId,
                std::move(previewErr), _preloadBusy.load(std::memory_order_relaxed), _preloadedTrackId};
    }

    const bool radio = _radioActive.load(std::memory_order_acquire);
    const bool cloud = _cloudActive.load(std::memory_order_acquire);
    const bool cloudFailed = _cloudFailed.load(std::memory_order_acquire);
    const EngineStats stats = _engine.stats();
    const bool streamFailed = !radio && (cloudFailed || stats.failed);
    const EngineErrorKind errKind =
        cloudFailed ? _cloudErrorKind.load(std::memory_order_acquire) : stats.errorKind;

    std::lock_guard lock(_settingsMutex);
    const int64_t duration = radio ? -1 : (_engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs);
    const int64_t position = radio ? 0 : (std::max<int64_t>)(0, _engine.positionMs());
    const bool active = radio || cloud || !_file.empty();
    const bool drained = !radio && !streamFailed && active && stats.eof && stats.ringEmpty;
    if (drained && _engine.playing()) _engine.pause();
    if (streamFailed && _engine.playing()) _engine.pause();

    std::string error;
    if (radio && _error.empty()) error = _radio.lastError();
    else if (streamFailed && _error.empty()) error = _engine.streamError();
    else error = _error;

    std::string previewErr = std::move(_previewError);
    _previewError.clear();
    return {_file,
            _title,
            _artist,
            error,
            position,
            duration,
            _engine.playing() && !streamFailed,
            active || cloudFailed,
            false,
            radio,
            radio ? _radioTrackId : _trackId,
            radio ? _radioCoverSource : _coverSource,
            _videoId,
            gen,
            drained,
            streamFailed,
            errKind,
            _streamIsWebm,
            _fromCache,
            radio ? _radioStationName : std::string{},
            radio ? _radioStreamTitle : std::string{},
            _engine.crossfading(),
            _engine.autoMixing(),
            radio ? 1.0f : _playbackSpeed,
            radio ? std::string("live") : _audioCodec,
            radio ? 0 : _audioBitrateKbps,
            radio ? std::string("radio") : _audioSource,
            radio ? 0 : _audioItag,
            _engine.previewActive() || (_previewJob != nullptr),
            _previewTrackId,
            std::move(previewErr),
            _preloadBusy.load(std::memory_order_relaxed),
            _preloadedTrackId,
            _output.exclusive(),
            _output.sampleRate(),
            _output.endpointBits(),
            _output.failureHint() ? std::string(_output.failureHint()) : std::string{},
            stats.speechFramesDropped};
}

std::size_t PlaybackController::render(float* stereo, std::size_t frames) {
    if (!stereo || frames == 0) return 0;
    const uint32_t expectedChannels = (std::max<uint32_t>)(1, _engine.channels());
    if (expectedChannels == 2) {
        uint32_t actualChannels = 0;
        const std::size_t got = _engine.read(stereo, frames, 2, &actualChannels);
        if (actualChannels == 2 || got == 0) return got;
        return 0;
    }

    const uint32_t bufChannels = (std::max<uint32_t>)(1, (std::min<uint32_t>)(expectedChannels, 8));
    if (_sourceBuffer.size() < frames * bufChannels) _sourceBuffer.resize(frames * bufChannels);
    uint32_t channels = 0;
    const std::size_t readFrames = _engine.read(_sourceBuffer.data(), frames, bufChannels, &channels);
    if (readFrames == 0 || channels == 0 || channels > bufChannels) return 0;
    if (channels == 2) {
        std::copy_n(_sourceBuffer.data(), readFrames * 2, stereo);
        return readFrames;
    }
    for (std::size_t frame = 0; frame < readFrames; ++frame) {
        const float* source = _sourceBuffer.data() + frame * channels;
        float left = source[0];
        float right = channels > 1 ? source[1] : source[0];
        constexpr float kSurroundGain = 0.70710678f;
        if (channels == 3 || channels == 5 || channels == 6 || channels == 8) {
            left += source[2] * kSurroundGain;
            right += source[2] * kSurroundGain;
        }
        if (channels == 4 || channels == 5) {
            left += source[channels == 4 ? 2 : 3] * kSurroundGain;
            right += source[channels == 4 ? 3 : 4] * kSurroundGain;
        } else if (channels == 6 || channels == 8) {
            left += source[4] * kSurroundGain;
            right += source[5] * kSurroundGain;
            if (channels == 8) {
                left += source[6] * kSurroundGain;
                right += source[7] * kSurroundGain;
            }
        }
        stereo[frame * 2] = left;
        stereo[frame * 2 + 1] = right;
    }
    return readFrames;
}

} // namespace ot::audio
