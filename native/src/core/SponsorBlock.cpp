#include "core/SponsorBlock.h"

#include "core/Http.h"
#include "core/JsonSafe.h"
#include "core/Log.h"
#include "core/Util.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <nlohmann/json.hpp>
#include <sstream>

namespace ot::core {

namespace {

constexpr const char* kSponsorBlockHost = "sponsor.ajay.app";
constexpr const char* kSponsorBlockPrefix = "https://sponsor.ajay.app/api/skipSegments/";
constexpr int64_t kRetryAfterMs = 30'000;
constexpr int64_t kDurationToleranceMs = 3'000;
constexpr int64_t kMergeGapMs = 500;
constexpr int64_t kMinSegmentMs = 1'000;
constexpr size_t kMaxCacheEntries = 64;
constexpr size_t kMaxSegmentsPerVideo = 128;

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string percentEncode(std::string_view s) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

bool isValidCategoryChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

std::string trimLower(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (isValidCategoryChar(lc)) out.push_back(lc);
    }
    return out;
}

void appendSegmentJson(const nlohmann::json& arr, int64_t defaultDurationMs, std::vector<SponsorBlock::Segment>& out) {
    if (!arr.is_array()) return;
    for (const auto& item : arr) {
        if (out.size() >= kMaxSegmentsPerVideo) break;
        if (!item.is_object()) continue;
        const std::string action = jsonStr(item, "actionType", "skip");
        if (action != "skip") continue;
        const auto segIt = item.find("segment");
        if (segIt == item.end() || !segIt->is_array() || segIt->size() < 2) continue;
        if (!(*segIt)[0].is_number() || !(*segIt)[1].is_number()) continue;
        const double startSec = (*segIt)[0].get<double>();
        const double endSec = (*segIt)[1].get<double>();
        if (!std::isfinite(startSec) || !std::isfinite(endSec)) continue;
        if (startSec < 0.0 || endSec <= startSec || endSec > 86'400.0) continue;
        int64_t vidDurMs = defaultDurationMs;
        if (const auto dIt = item.find("videoDuration"); dIt != item.end() && dIt->is_number()) {
            const double d = dIt->get<double>();
            if (std::isfinite(d) && d > 0.0 && d <= 86'400.0) vidDurMs = static_cast<int64_t>(std::llround(d * 1000.0));
        }
        SponsorBlock::Segment s;
        s.startMs = static_cast<int64_t>(std::llround(startSec * 1000.0));
        s.endMs = static_cast<int64_t>(std::llround(endSec * 1000.0));
        s.category = jsonStr(item, "category", "sponsor");
        s.videoDurationMs = vidDurMs;
        out.push_back(std::move(s));
    }
}

} // namespace

SponsorBlock::SponsorBlock()
    : _categories(defaultCategories()), _workerState(std::make_shared<WorkerState>()) {}

SponsorBlock::~SponsorBlock() {
    _workerState->generation.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard lock(_workerState->queueMutex);
        _workerState->stopping = true;
        _workerState->nextJob.reset();
    }
    _workerState->cv.notify_all();
    if (_worker.joinable()) _worker.join();
}

std::vector<std::string> SponsorBlock::defaultCategories() {
    return {"music_offtopic", "sponsor", "selfpromo", "interaction"};
}

std::vector<std::string> SponsorBlock::parseCategoriesCsv(std::string_view csv) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= csv.size()) {
        const size_t comma = csv.find(',', pos);
        const std::string_view part = comma == std::string_view::npos ? csv.substr(pos) : csv.substr(pos, comma - pos);
        std::string cat = trimLower(part);
        if (!cat.empty() && std::find(out.begin(), out.end(), cat) == out.end()) out.push_back(std::move(cat));
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    if (out.empty()) return defaultCategories();
    return out;
}

std::string SponsorBlock::categoriesKey(const std::vector<std::string>& categories) {
    std::vector<std::string> sorted = categories;
    std::sort(sorted.begin(), sorted.end());
    std::string key;
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (i > 0) key.push_back(',');
        key += sorted[i];
    }
    return key;
}

std::string SponsorBlock::sha256Hex(std::string_view data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(::BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    std::array<unsigned char, 32> digest{};
    const NTSTATUS st = ::BCryptHash(
        alg, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())), static_cast<ULONG>(data.size()),
        digest.data(), static_cast<ULONG>(digest.size()));
    ::BCryptCloseAlgorithmProvider(alg, 0);
    if (!BCRYPT_SUCCESS(st)) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (unsigned char b : digest) {
        hex.push_back(kHex[(b >> 4) & 0xF]);
        hex.push_back(kHex[b & 0xF]);
    }
    return hex;
}

bool SponsorBlock::isAllowedEndpointUrl(std::string_view url) {
    if (!url.starts_with(kSponsorBlockPrefix)) return false;
    // Ensure no userinfo, query injection altering host, or path traversal.
    const std::string_view rest = url.substr(std::char_traits<char>::length(kSponsorBlockPrefix));
    if (rest.size() < 4) return false;
    for (size_t i = 0; i < 4; ++i) {
        const char c = rest[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    if (rest.size() > 4 && rest[4] != '?') return false;
    if (url.find("..") != std::string_view::npos || url.find('@') != std::string_view::npos) return false;
    return true;
}

std::string SponsorBlock::buildHashPrefixUrl(std::string_view videoId, const std::vector<std::string>& categories) {
    if (videoId.empty()) return {};
    const std::string hash = sha256Hex(videoId);
    if (hash.size() < 4) return {};
    const std::string prefix = hash.substr(0, 4);
    nlohmann::json catArr = nlohmann::json::array();
    for (const auto& c : categories) {
        const std::string clean = trimLower(c);
        if (!clean.empty()) catArr.push_back(clean);
    }
    if (catArr.empty()) {
        for (const auto& c : defaultCategories()) catArr.push_back(c);
    }
    const std::string url = std::string(kSponsorBlockPrefix) + prefix + "?categories=" + percentEncode(catArr.dump()) +
                            "&actionTypes=" + percentEncode("[\"skip\"]");
    return isAllowedEndpointUrl(url) ? url : std::string{};
}

std::vector<SponsorBlock::Segment> SponsorBlock::parseResponse(std::string_view jsonText, std::string_view videoId) {
    if (jsonText.empty()) return {};
    nlohmann::json root = nlohmann::json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_array()) return {};

    std::vector<Segment> out;
    for (const auto& entry : root) {
        if (!entry.is_object()) continue;
        if (entry.contains("videoID") && entry["videoID"].is_string()) {
            // Hash-prefix response shape: [{ "videoID": "...", "segments": [...] }]
            if (entry["videoID"].get<std::string>() != videoId) continue;
            if (const auto segs = entry.find("segments"); segs != entry.end()) appendSegmentJson(*segs, 0, out);
        } else if (entry.contains("segment")) {
            // Direct response shape (unit tests): [{ "segment": [s, e], ... }]
            appendSegmentJson(nlohmann::json::array({entry}), 0, out);
        }
    }
    return out;
}

std::vector<SponsorBlock::Segment> SponsorBlock::normalize(std::vector<Segment> segments, int64_t videoDurationMs) {
    std::vector<Segment> filtered;
    filtered.reserve(segments.size());
    for (auto& s : segments) {
        if (s.startMs < 0 || s.endMs <= s.startMs) continue;
        if (videoDurationMs > 0 && s.videoDurationMs > 0 &&
            std::llabs(s.videoDurationMs - videoDurationMs) > kDurationToleranceMs) {
            continue;
        }
        if (videoDurationMs > 0 && s.startMs >= videoDurationMs) continue;
        if (videoDurationMs > 0 && s.endMs > videoDurationMs) s.endMs = videoDurationMs;
        filtered.push_back(std::move(s));
    }
    std::sort(filtered.begin(), filtered.end(), [](const Segment& a, const Segment& b) {
        return a.startMs != b.startMs ? a.startMs < b.startMs : a.endMs < b.endMs;
    });

    std::vector<Segment> merged;
    for (auto& s : filtered) {
        if (!merged.empty() && s.startMs <= merged.back().endMs + kMergeGapMs) {
            merged.back().endMs = std::max(merged.back().endMs, s.endMs);
        } else {
            merged.push_back(std::move(s));
        }
    }

    std::vector<Segment> out;
    for (auto& s : merged) {
        if (s.endMs - s.startMs >= kMinSegmentMs) out.push_back(std::move(s));
    }
    return out;
}

std::vector<SponsorBlock::Segment> SponsorBlock::fetchSegments(const std::string& videoId,
                                                               const std::vector<std::string>& categories) {
    const std::string url = buildHashPrefixUrl(videoId, categories);
    if (url.empty() || !isAllowedEndpointUrl(url)) return {};
    const HttpResponse resp = HttpClient::get().get(url, {{"Accept", "application/json"}});
    if (resp.status == 404) return {};
    if (!resp.ok()) {
        Log::warn("SponsorBlock", std::string("HTTP ") + std::to_string(resp.status) + " from " + kSponsorBlockHost);
        return {};
    }
    return parseResponse(resp.body, videoId);
}

std::string SponsorBlock::categoryLabel(std::string_view category) {
    if (category == "music_offtopic") return "non-music section";
    if (category == "sponsor") return "sponsor";
    if (category == "selfpromo") return "self-promo";
    if (category == "interaction") return "interaction reminder";
    if (category == "intro") return "intro";
    if (category == "outro") return "outro";
    if (category == "preview") return "preview";
    if (category == "filler") return "filler";
    return "segment";
}

void SponsorBlock::setEnabled(bool enabled) {
    if (_enabled == enabled) return;
    _enabled = enabled;
    if (!_enabled) {
        _segments.clear();
        _armed.clear();
        _lastSkipped = -1;
        _requestKey.clear();
        _state = State::Idle;
    } else if (!_videoId.empty()) {
        ensureFetched();
    }
}

void SponsorBlock::setCategoriesCsv(std::string_view csv) { setCategories(parseCategoriesCsv(csv)); }

void SponsorBlock::setCategories(std::vector<std::string> categories) {
    if (categories.empty()) categories = defaultCategories();
    if (categoriesKey(categories) == categoriesKey(_categories)) return;
    _categories = std::move(categories);
    _requestKey.clear();
    if (_enabled && !_videoId.empty()) ensureFetched();
}

void SponsorBlock::setVideo(const std::string& videoId, int64_t videoDurationMs) {
    if (videoId == _videoId && (videoDurationMs <= 0 || videoDurationMs == _videoDurationMs)) return;
    _workerState->generation.fetch_add(1, std::memory_order_acq_rel);
    _videoId = videoId;
    _videoDurationMs = videoDurationMs;
    _requestKey.clear();
    _segments.clear();
    _armed.clear();
    _lastSkipped = -1;
    _lastPos = -1;
    _state = State::Idle;
    _failedAtMs = 0;
    if (!_videoId.empty() && _enabled) ensureFetched();
}

void SponsorBlock::setSegmentsForTest(std::vector<Segment> raw, int64_t videoDurationMs) {
    _videoDurationMs = videoDurationMs;
    apply(raw);
    _state = State::Ready;
}

const SponsorBlock::Segment* SponsorBlock::lastSkipped() const {
    if (_lastSkipped < 0 || static_cast<size_t>(_lastSkipped) >= _segments.size()) return nullptr;
    return &_segments[static_cast<size_t>(_lastSkipped)];
}

void SponsorBlock::apply(const std::vector<Segment>& raw) {
    _segments = normalize(raw, _videoDurationMs);
    _armed.assign(_segments.size(), 1);
    _lastSkipped = -1;
}

const std::vector<SponsorBlock::Segment>* SponsorBlock::findCache(const std::string& key) const {
    for (const auto& e : _cache) {
        if (e.key == key) return &e.raw;
    }
    return nullptr;
}

void SponsorBlock::storeCache(std::string key, std::vector<Segment> raw) {
    for (auto& e : _cache) {
        if (e.key == key) {
            e.raw = std::move(raw);
            return;
        }
    }
    if (_cache.size() >= kMaxCacheEntries) _cache.erase(_cache.begin());
    _cache.push_back({std::move(key), std::move(raw)});
}

void SponsorBlock::ensureWorkerStarted() {
    if (_worker.joinable()) return;
    auto st = _workerState;
    _worker = std::thread([st] {
        for (;;) {
            FetchJob job;
            {
                std::unique_lock lock(st->queueMutex);
                st->cv.wait(lock, [&] { return st->stopping || st->nextJob.has_value(); });
                if (st->stopping) return;
                job = std::move(*st->nextJob);
                st->nextJob.reset();
            }
            if (job.generation != st->generation.load(std::memory_order_acquire)) continue;
            const std::string url = buildHashPrefixUrl(job.videoId, job.categories);
            bool ok = false;
            std::vector<Segment> raw;
            if (!url.empty() && isAllowedEndpointUrl(url)) {
                const HttpResponse resp = HttpClient::get().get(url, {{"Accept", "application/json"}});
                if (resp.status == 404) {
                    ok = true;
                } else if (resp.ok()) {
                    raw = parseResponse(resp.body, job.videoId);
                    ok = true;
                }
            }
            if (job.generation != st->generation.load(std::memory_order_acquire)) continue;
            std::lock_guard lock(st->pendingMutex);
            st->pending = PendingResult{job.generation, std::move(job.cacheKey), std::move(job.videoId), ok,
                                        std::move(raw)};
        }
    });
}

void SponsorBlock::ensureFetched() {
    if (!_enabled || _videoId.empty()) return;
    const std::string catKey = categoriesKey(_categories);
    const std::string cacheKey = _videoId + '\n' + catKey;
    if (_requestKey == cacheKey && (_state == State::Loading || _state == State::Ready)) return;
    if (_state == State::Failed && steadyNowMs() - _failedAtMs < kRetryAfterMs) return;

    if (const auto* hit = findCache(cacheKey)) {
        _requestKey = cacheKey;
        apply(*hit);
        _state = State::Ready;
        return;
    }

    ensureWorkerStarted();
    _requestKey = cacheKey;
    _state = State::Loading;
    FetchJob job;
    job.generation = _workerState->generation.load(std::memory_order_acquire);
    job.cacheKey = cacheKey;
    job.videoId = _videoId;
    job.categories = _categories;
    {
        std::lock_guard lock(_workerState->queueMutex);
        _workerState->nextJob = std::move(job);
    }
    _workerState->cv.notify_one();
}

void SponsorBlock::poll() {
    std::optional<PendingResult> result;
    {
        std::lock_guard lock(_workerState->pendingMutex);
        if (_workerState->pending) {
            result = std::move(_workerState->pending);
            _workerState->pending.reset();
        }
    }
    if (!result) return;
    if (result->generation != _workerState->generation.load(std::memory_order_acquire)) return;
    if (result->ok) {
        storeCache(result->cacheKey, result->raw);
        apply(result->raw);
        _state = State::Ready;
    } else {
        _state = State::Failed;
        _failedAtMs = steadyNowMs();
    }
}

std::optional<int64_t> SponsorBlock::check(int64_t positionMs) {
    poll();
    if (!_enabled || _videoId.empty()) return std::nullopt;
    const std::string desired = _videoId + '\n' + categoriesKey(_categories);
    if (_requestKey != desired && _state != State::Loading) ensureFetched();
    if (positionMs <= 0) {
        _lastPos = positionMs;
        return std::nullopt;
    }

    const bool jumpedBack = _lastPos >= 0 && positionMs + 500 < _lastPos;
    _lastPos = positionMs;

    for (size_t i = 0; i < _segments.size(); ++i) {
        const auto& s = _segments[i];
        if (positionMs < s.startMs || (jumpedBack && positionMs <= s.startMs + 1'000)) {
            _armed[i] = 1;
        }
    }

    for (size_t i = 0; i < _segments.size(); ++i) {
        const auto& s = _segments[i];
        if (_armed[i] && positionMs >= s.startMs && positionMs < s.endMs - 250) {
            _armed[i] = 0;
            _lastSkipped = static_cast<int>(i);
            return s.endMs;
        }
    }
    return std::nullopt;
}

std::wstring SponsorBlock::sidecarPathForMedia(std::wstring_view mediaPath) {
    if (mediaPath.empty()) return {};
    return std::wstring(mediaPath) + L".sb.json";
}

bool SponsorBlock::saveSegmentsSidecar(std::wstring_view mediaPath, const std::vector<Segment>& segments) {
    const std::wstring sidecar = sidecarPathForMedia(mediaPath);
    if (sidecar.empty()) return false;
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& s : segments) {
        arr.push_back({
            {"startMs", s.startMs},
            {"endMs", s.endMs},
            {"category", s.category},
            {"videoDurationMs", s.videoDurationMs},
        });
    }
    return writeFileUtf8(fs::path(sidecar), arr.dump(), false);
}

std::vector<SponsorBlock::Segment> SponsorBlock::loadSegmentsSidecar(std::wstring_view mediaPath) {
    std::vector<Segment> out;
    const std::wstring sidecar = sidecarPathForMedia(mediaPath);
    if (sidecar.empty()) return out;
    const auto text = readFileUtf8(fs::path(sidecar));
    if (!text || text->empty()) return out;
    const nlohmann::json doc = nlohmann::json::parse(*text, nullptr, false);
    if (doc.is_discarded() || !doc.is_array()) return out;
    for (const auto& item : doc) {
        if (out.size() >= kMaxSegmentsPerVideo) break;
        if (!item.is_object()) continue;
        Segment seg{};
        seg.startMs = jsonInt64(item, "startMs", 0);
        seg.endMs = jsonInt64(item, "endMs", 0);
        seg.category = jsonStr(item, "category");
        seg.videoDurationMs = jsonInt64(item, "videoDurationMs", 0);
        if (seg.startMs >= 0 && seg.endMs > seg.startMs) out.push_back(std::move(seg));
    }
    return out;
}

bool SponsorBlock::setVideoOrOffline(const std::string& videoId, std::wstring_view mediaPath, int64_t videoDurationMs) {
    const auto offline = loadSegmentsSidecar(mediaPath);
    if (!offline.empty()) {
        _workerState->generation.fetch_add(1, std::memory_order_acq_rel);
        _videoId = videoId.empty() ? "offline" : videoId;
        _videoDurationMs = videoDurationMs;
        _requestKey = _videoId + '\n' + categoriesKey(_categories);
        _lastSkipped = -1;
        _lastPos = -1;
        apply(offline);
        _state = State::Ready;
        return true;
    }
    setVideo(videoId, videoDurationMs);
    return false;
}

} // namespace ot::core
