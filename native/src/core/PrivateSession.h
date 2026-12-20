// Private session mode (Wave 2A, D1-05): mirrors ShadeTube 0.18.0 src/app/PrivateSession.
// While active, local listening history, Listening Stats, Library recents, Radio recents,
// Last.fm / ListenBrainz scrobbling, and Discord Rich Presence are paused.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace ot::core::privsession {

inline constexpr int64_t kHours = 6;

enum class Ends { AfterHours, AtRestart };
Ends endsFromSetting(std::string_view value);
const char* settingValue(Ends e);

struct State {
    bool on = false;
    int64_t startedAt = 0;  // unix seconds
    int64_t endsAt = 0;     // unix seconds; 0 = until app restart
};

enum class Recorder { History, Stats, LibraryRecents, RadioRecents, Scrobble, Discord };

State begin(int64_t nowSec, Ends ends);
bool activeAt(const State& s, int64_t nowSec);
int64_t persisted(const State& s, int64_t nowSec);
State restore(int64_t savedEndsAt, int64_t nowSec);
bool recordsWith(const State& s, Recorder r, int64_t nowSec);

// Process-wide session (UI thread).
void setClock(std::function<int64_t()> clock);
int64_t now();
void init(int64_t savedEndsAt);
bool active();
const State& state();
void start(Ends ends);
void stop();
void toggle(Ends ends);
bool records(Recorder r);
bool tick();
int64_t persistValue();
void onChanged(std::function<void()> fn);

} // namespace ot::core::privsession
