#include "audio/PlaybackController.h"

#include "audio/HttpMediaBuffer.h"
#include "audio/MixGains.h"
#include "core/Log.h"
#include "core/Util.h"

#include <objbase.h>

#include <algorithm>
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

PlaybackController::~PlaybackController() { stop(); }

void PlaybackController::setStreamDependencies(std::shared_ptr<StreamResolver> resolver, AudioCacheStore* cache) {
    std::lock_guard lock(_settingsMutex);
    _resolver = std::move(resolver);
    _cache = cache;
}

bool PlaybackController::playFile(const std::filesystem::path& file, std::string title, std::string artist,
                                  int64_t durationHintMs, std::wstring_view outputDeviceId, bool exclusive,
                                  float volume, std::string* error) {
    stop();
    const uint64_t gen = _generation.fetch_add(1, std::memory_order_acq_rel) + 1;
    (void)gen;
    _error.clear();
    std::string engineError;
    if (!_engine.open(file, &engineError)) {
        _error = engineError.empty() ? "could not open the audio file" : std::move(engineError);
        if (error) *error = _error;
        return false;
    }
    _engine.setOutputDeviceId(outputDeviceId);

    if (!_output.open(outputDeviceId, static_cast<int>(_engine.sampleRate()), 2, exclusive)) {
        _error = ot::core::toUtf8(_output.lastError());
        _engine.close();
        if (error) *error = _error;
        return false;
    }

    _file = file;
    _title = std::move(title);
    _artist = std::move(artist);
    _trackId.clear();
    _videoId.clear();
    _coverSource.clear();
    _durationHintMs = durationHintMs;
    _streamIsWebm = false;
    _fromCache = false;
    {
        std::lock_guard lock(_settingsMutex);
        _volume = volume;
        _engine.setSpeech(_speech);
        _engine.setEqualizer(_equalizer);
        _engine.setDeviceEqProfiles(_deviceEqProfiles);
        _engine.setVolume(_volume);
        _engine.setReplayGain(0.0f, 1.0f);
        _engine.setPlaybackSpeed(_playbackSpeed);
        _engine.setFadeOutGain(1.0f);
        _hasTrackLoudness = false;
    }
    if (!_output.startRender([this](float* out, std::size_t frames) { return render(out, frames); })) {
        _error = "could not start the audio output thread";
        _output.close();
        _engine.close();
        _file.clear();
        _title.clear();
        _artist.clear();
        if (error) *error = _error;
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
    _error.clear();

    std::shared_ptr<StreamResolver> resolver;
    AudioCacheStore* cache = nullptr;
    {
        std::lock_guard lock(_settingsMutex);
        if (!_resolver) _resolver = std::make_shared<StreamResolver>();
        resolver = _resolver;
        cache = _cache;
        _volume = volume;
    }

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
                                         deviceId, exclusive]() mutable {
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
            if (cachedPath.empty()) {
                TrackResolveRequest treq;
                treq.trackId = req.trackId;
                treq.videoId = !knownVideoId.empty() ? knownVideoId : req.videoId;
                treq.title = req.title;
                treq.artist = req.artist;
                treq.album = req.album;
                treq.durationMs = req.durationHintMs > 0 ? req.durationHintMs : 0;

                resolved = resolver->resolveTrack(treq, req.highQuality, req.allowWebm, req.bypassCache, &_cloudCancel);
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
                } else if (!req.bypassCache && cache && !resolved.videoId.empty()) {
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
                    buffer->setOnComplete([cache, vid = std::move(vid), itag, ext = std::move(ext)](
                                              const uint8_t* data, int64_t length) {
                        cache->storeBytes(vid, itag, ext, data, length, nullptr);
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
                _error.clear();
            }

            const int64_t seekTarget = _pendingSeekMs.exchange(-1, std::memory_order_acq_rel);
            if (seekTarget > 0) _engine.seekMs(seekTarget);
            _cloudActive.store(true, std::memory_order_release);
            const bool autoplay = _pendingAutoplay.load(std::memory_order_acquire);
            if (autoplay) _engine.play();
            ot::core::Log::info("Playback",
                                "playCloudTrack ready vid=" + _videoId + " autoplay=" + (autoplay ? "1" : "0") +
                                    " playing=" + (_engine.playing() ? "1" : "0") +
                                    " fromCache=" + (_fromCache ? "1" : "0"));
            ::CoUninitialize();
            _cloudStarting.store(false, std::memory_order_release);
        });
    } catch (const std::exception&) {
        _cloudStarting.store(false, std::memory_order_release);
        _cloudFailed.store(true, std::memory_order_release);
        _cloudErrorKind.store(EngineErrorKind::Other, std::memory_order_release);
        _error = "could not start stream resolution worker";
        if (error) *error = _error;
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
    _error.clear();
    {
        std::lock_guard lock(_settingsMutex);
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
                    _error = std::move(startError);
                } else if (_radioCancel.load(std::memory_order_relaxed)) {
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
                        _error = ot::core::toUtf8(_output.lastError());
                    } else if (!_output.startRender([this](float* out, std::size_t frames) {
                                   return render(out, frames);
                               })) {
                        _error = "could not start the radio audio output thread";
                    } else {
                        _radioActive.store(true, std::memory_order_release);
                        _error.clear();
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
        _radioTrackId.clear();
        _radioCoverSource.clear();
        _title.clear();
        _artist.clear();
        _error = "could not start the radio connection worker";
        if (error) *error = _error;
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
    if (_file.empty() && !_radioActive.load(std::memory_order_acquire) &&
        !_cloudActive.load(std::memory_order_acquire))
        return;
    if (_engine.playing()) {
        ot::core::Log::info("Playback", "toggle -> pause vid=" + _videoId);
        _engine.pause();
        return;
    }
    const int64_t duration = _radioActive.load(std::memory_order_acquire)
                                 ? -1
                                 : _engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs;
    if (duration > 0 && _engine.positionMs() >= duration) _engine.seekMs(0);
    ot::core::Log::info("Playback", "toggle -> play vid=" + _videoId);
    _engine.play();
}

void PlaybackController::pause() {
    if (_cloudStarting.load(std::memory_order_acquire)) {
        ot::core::Log::info("Playback", "pause while starting -> autoplay=0 vid=" + _videoId);
        _pendingAutoplay.store(false, std::memory_order_release);
        return;
    }
    if (!_radioStarting.load(std::memory_order_acquire)) {
        if (_engine.playing()) ot::core::Log::info("Playback", "pause vid=" + _videoId);
        _engine.pause();
    }
}

void PlaybackController::seekMs(int64_t positionMs) {
    if (positionMs < 0) positionMs = 0;
    if (_cloudStarting.load(std::memory_order_acquire)) {
        if (_durationHintMs > 0) positionMs = (std::min)(positionMs, _durationHintMs);
        _pendingSeekMs.store(positionMs, std::memory_order_release);
        return;
    }
    if ((_file.empty() && !_cloudActive.load(std::memory_order_acquire)) ||
        _radioStarting.load(std::memory_order_acquire))
        return;
    const int64_t duration = _engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs;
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
    const uint64_t gen = _generation.load(std::memory_order_acquire);
    if (_radioStarting.load(std::memory_order_acquire)) {
        std::lock_guard lock(_settingsMutex);
        return {{}, _title, _artist, {}, 0, -1, false, true, true, true, _radioTrackId, _radioCoverSource, {}, gen,
                false, false, EngineErrorKind::None, false, false, _radioStationName, _radioStreamTitle, false, false,
                1.0f};
    }

    if (_cloudStarting.load(std::memory_order_acquire)) {
        std::lock_guard lock(_settingsMutex);
        const int64_t pendingSeek = _pendingSeekMs.load(std::memory_order_acquire);
        return {{}, _title, _artist, {}, pendingSeek > 0 ? pendingSeek : 0, _durationHintMs, false, true, true, false,
                _trackId, _coverSource, _videoId, gen, false, false, EngineErrorKind::None, false, false, {}, {},
                false, false, _playbackSpeed};
    }

    const bool radio = _radioActive.load(std::memory_order_acquire);
    const bool cloud = _cloudActive.load(std::memory_order_acquire);
    const bool cloudFailed = _cloudFailed.load(std::memory_order_acquire);
    const EngineStats stats = _engine.stats();
    const bool streamFailed = !radio && (cloudFailed || stats.failed);
    const EngineErrorKind errKind =
        cloudFailed ? _cloudErrorKind.load(std::memory_order_acquire) : stats.errorKind;

    const int64_t duration = radio ? -1 : (_engine.durationMs() > 0 ? _engine.durationMs() : _durationHintMs);
    const int64_t position = radio ? 0 : (std::max<int64_t>)(0, _engine.positionMs());
    const bool active = radio || cloud || !_file.empty();
    const bool drained = !radio && !streamFailed && active && stats.eof && stats.ringEmpty;
    if (drained && _engine.playing()) _engine.pause();
    if (streamFailed && _engine.playing()) _engine.pause();

    std::lock_guard lock(_settingsMutex);
    std::string error;
    if (radio && _error.empty()) error = _radio.lastError();
    else if (streamFailed && _error.empty()) error = _engine.streamError();
    else error = _error;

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
            radio ? 1.0f : _playbackSpeed};
}

std::size_t PlaybackController::render(float* stereo, std::size_t frames) {
    if (!stereo || frames == 0) return 0;
    const uint32_t channels = (std::max<uint32_t>)(1, _engine.channels());
    if (channels == 2) return _engine.read(stereo, frames);

    _sourceBuffer.resize(frames * channels);
    const std::size_t readFrames = _engine.read(_sourceBuffer.data(), frames);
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
