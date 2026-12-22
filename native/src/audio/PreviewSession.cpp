#include "audio/PreviewSession.h"

#include "audio/TrackPreview.h"

#include <algorithm>

namespace ot::audio::preview {

namespace {
constexpr std::size_t kCacheSize = 64;
} // namespace

Mode parseMode(std::string_view text) {
    if (text == "menu") return Mode::Menu;
    if (text == "off") return Mode::Off;
    return Mode::Hold;
}

const char* modeName(Mode m) { return m == Mode::Menu ? "menu" : m == Mode::Off ? "off" : "hold"; }

int64_t startPoint(int64_t durationMs, const std::vector<std::pair<int64_t, int64_t>>& skip) {
    std::vector<SkipSegment> segs;
    segs.reserve(skip.size());
    for (const auto& [s, e] : skip) segs.push_back({s, e});
    return computePreviewStartMs(durationMs, segs);
}

std::string Collection::key() const {
    switch (kind) {
        case Kind::Album: return "album:" + id;
        case Kind::Playlist: return "playlist:" + id;
        case Kind::Artist: return "artist:" + id;
        case Kind::Liked: return "liked";
        case Kind::None: break;
    }
    return {};
}

Target songTarget(const PreviewTrack& t) {
    Target out;
    out.track = t;
    return out;
}

bool Session::begin(Target target, Trigger trigger, double nowMs) {
    if (mode == Mode::Off || (trigger == Trigger::Hold && mode != Mode::Hold)) return false;
    if (target.track ? !port_.canPreview(*target.track) : target.collection.kind == Collection::Kind::None) return false;
    stopActive();
    ++id_;
    target_ = std::move(target);
    trigger_ = trigger;
    held_ = trigger == Trigger::Hold;
    began_ = nowMs;
    song_.reset();
    hint_ = Hint::None;
    if (target_.track) {
        startSong(*target_.track, nowMs);
        return true;
    }
    const std::string key = target_.collection.key();
    for (const auto& [k, song] : cache_) {
        if (k == key) {
            const PreviewTrack cached = song;
            startSong(cached, nowMs);
            return true;
        }
    }
    setPhase(Phase::Looking, nowMs);
    looking_ = true;
    if (!port_.lookup(id_, target_.collection)) {
        looking_ = false;
        showHint(Hint::NoSong, nowMs);
    }
    return true;
}

bool Session::toggle(Target target, double nowMs) {
    if (active()) {
        stopActive();
        return true;
    }
    return begin(std::move(target), Trigger::Key, nowMs);
}

void Session::startSong(const PreviewTrack& song, double nowMs) {
    song_ = song;
    if (!song.id.empty() && song.id == port_.currentTrackId()) {
        showHint(Hint::AlreadyPlaying, nowMs);
        return;
    }
    if (!port_.canPreview(song)) {
        showHint(Hint::NoSong, nowMs);
        return;
    }
    setPhase(Phase::Resolving, nowMs);
    started_ = true;
    if (!port_.start(id_, song)) {
        started_ = false;
        showHint(Hint::Failed, nowMs);
    }
}

void Session::release(double) {
    if (!held_) return;
    held_ = false;
    stopActive();
}

bool Session::escape() {
    if (!active()) return false;
    stopActive();
    return true;
}

void Session::tick(double nowMs) {
    switch (phase_) {
        case Phase::Playing:
            if (nowMs - phaseAt_ >= kLimitMs) stopActive();
            break;
        case Phase::Looking:
        case Phase::Resolving:
            if (nowMs - began_ >= kResolveTimeoutMs) {
                looking_ = false;
                if (started_) {
                    started_ = false;
                    port_.stop(id_);
                }
                showHint(Hint::Failed, nowMs);
            }
            break;
        case Phase::Hint:
            if (!held_ && nowMs - phaseAt_ >= kHintMs) setPhase(Phase::Idle, nowMs);
            break;
        case Phase::Idle: break;
    }
}

void Session::found(uint64_t id, const PreviewTrack& song, double nowMs) {
    if (id != id_ || phase_ != Phase::Looking) return;
    looking_ = false;
    const std::string key = target_.collection.key();
    std::erase_if(cache_, [&](const auto& e) { return e.first == key; });
    cache_.emplace_back(key, song);
    if (cache_.size() > kCacheSize) cache_.erase(cache_.begin());
    startSong(song, nowMs);
}

void Session::notFound(uint64_t id, double nowMs) {
    if (id != id_ || phase_ != Phase::Looking) return;
    looking_ = false;
    showHint(Hint::NoSong, nowMs);
}

void Session::audioStarted(uint64_t id, double nowMs) {
    if (id != id_ || phase_ != Phase::Resolving || !started_) return;
    setPhase(Phase::Playing, nowMs);
}

void Session::failed(uint64_t id, double nowMs) {
    if (id != id_ || !started_) return;
    started_ = false;
    port_.stop(id_);
    showHint(Hint::Failed, nowMs);
}

void Session::ended(uint64_t id) {
    if (id != id_ || !started_) return;
    started_ = false;
    held_ = false;
    phase_ = Phase::Idle;
    hint_ = Hint::None;
}

float Session::progress(double nowMs) const {
    if (phase_ != Phase::Playing) return 0.0f;
    return static_cast<float>(std::clamp((nowMs - phaseAt_) / kLimitMs, 0.0, 1.0));
}

void Session::showHint(Hint h, double nowMs) {
    hint_ = h;
    setPhase(Phase::Hint, nowMs);
}

void Session::setPhase(Phase p, double nowMs) {
    phase_ = p;
    phaseAt_ = nowMs;
    if (p == Phase::Idle) hint_ = Hint::None;
}

void Session::stopActive() {
    looking_ = false;
    if (started_) {
        started_ = false;
        port_.stop(id_);
    }
    phase_ = Phase::Idle;
    hint_ = Hint::None;
    held_ = false;
}

} // namespace ot::audio::preview
