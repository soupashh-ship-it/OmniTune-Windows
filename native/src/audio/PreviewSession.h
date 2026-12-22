#pragma once
// 20-second song preview state machine ported from ShadeTube 0.18.0 (app/PreviewSession.h).
// Standalone (std only; tests/preview compiles it directly).
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ot::audio::preview {

enum class Mode { Hold, Menu, Off };
Mode parseMode(std::string_view text);
const char* modeName(Mode m);

inline constexpr double kHoldMs = 350.0;
inline constexpr double kLimitMs = 20'000.0;
inline constexpr double kResolveTimeoutMs = 12'000.0;
inline constexpr double kHintMs = 1'800.0;

struct PreviewTrack {
    std::string id;
    std::string videoId;
    std::string title;
    std::string artist;
    std::string album;
    std::wstring localPath;
    int64_t durationMs = 0;
    bool playable = true;
};

int64_t startPoint(int64_t durationMs, const std::vector<std::pair<int64_t, int64_t>>& skip = {});

struct Collection {
    enum class Kind { None, Album, Playlist, Artist, Liked };
    Kind kind = Kind::None;
    std::string id;
    std::string key() const;
};

struct Target {
    std::optional<PreviewTrack> track;
    Collection collection;
    std::wstring title;
    std::wstring subtitle;
};
Target songTarget(const PreviewTrack& t);

enum class Trigger { Hold, Menu, Key };
enum class Phase { Idle, Looking, Resolving, Playing, Hint };
enum class Hint { None, AlreadyPlaying, NoSong, Failed };

class Port {
public:
    virtual ~Port() = default;
    virtual std::string currentTrackId() const = 0;
    virtual bool canPreview(const PreviewTrack& t) const = 0;
    virtual bool lookup(uint64_t id, const Collection& c) = 0;
    virtual bool start(uint64_t id, const PreviewTrack& song) = 0;
    virtual void stop(uint64_t id) = 0;
};

class Session {
public:
    explicit Session(Port& port) : port_(port) {}
    Mode mode = Mode::Hold;

    bool begin(Target target, Trigger trigger, double nowMs);
    bool toggle(Target target, double nowMs);
    void release(double nowMs);
    bool escape();
    void tick(double nowMs);

    void found(uint64_t id, const PreviewTrack& song, double nowMs);
    void notFound(uint64_t id, double nowMs);
    void audioStarted(uint64_t id, double nowMs);
    void failed(uint64_t id, double nowMs);
    void ended(uint64_t id);

    Phase phase() const { return phase_; }
    bool active() const { return phase_ != Phase::Idle; }
    Hint hint() const { return hint_; }
    Trigger trigger() const { return trigger_; }
    bool held() const { return held_; }
    uint64_t id() const { return id_; }
    const Target& target() const { return target_; }
    const std::optional<PreviewTrack>& song() const { return song_; }
    float progress(double nowMs) const;
    double phaseSince() const { return phaseAt_; }

private:
    void startSong(const PreviewTrack& song, double nowMs);
    void showHint(Hint h, double nowMs);
    void setPhase(Phase p, double nowMs);
    void stopActive();

    Port& port_;
    Phase phase_ = Phase::Idle;
    Hint hint_ = Hint::None;
    Trigger trigger_ = Trigger::Hold;
    uint64_t id_ = 0;
    Target target_;
    std::optional<PreviewTrack> song_;
    double began_ = 0.0;
    double phaseAt_ = 0.0;
    bool held_ = false;
    bool started_ = false;
    bool looking_ = false;
    std::vector<std::pair<std::string, PreviewTrack>> cache_;
};

} // namespace ot::audio::preview
